// Step and slope handling for character capsules (contract character_motion.hpp), a port of the Rust
// `character_stepping.rs`: it turns the velocity a controller asked for into one that follows the ground, and
// lifts or lowers the body over steps. It uses the world's own casts, so a server, a client and a replay agree.
//
// The casts use a capsule `skin` thinner than the body, so a body resting against something does not start the
// cast already touching it.
#include "stepping.hpp"

#include <optional>
#include <vector>

#include "internal.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_coresdk_math/trig.hpp"
#include "retreat_engine_api/character_motion.hpp"
#include "retreat_engine_api/intangible.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_physics/query.hpp"

namespace retreat::engine_physics_app {
namespace {

using coresdk_math::Vec3;
using engine_api::CharacterGround;
using engine_api::Entity;
using engine_api::World;

constexpr float skin = 0.02F;
// How far below its feet a character that was in the air looks for ground.
constexpr float landing_probe = 0.03F;
// Upward speed above which an airborne or jumping character is left alone.
constexpr float rising_speed = 0.5F;
// How far past a step's edge the surface check looks.
constexpr float edge_reach = 0.03F;
// Shortest forward distance tried on top of a step.
constexpr float min_step_forward = 0.1F;
constexpr Vec3 up{0.0F, 1.0F, 0.0F};
constexpr Vec3 down{0.0F, -1.0F, 0.0F};

struct Walker {
    const engine_physics::BodyStore* store = nullptr;
    engine_api::CharacterStepping settings;
    CharacterGround ground;
    float half_height = 0.0F;
    float radius = 0.0F;
    // What its casts ignore: itself, and every moving body while it is intangible.
    engine_physics::BodyId self;
    bool fixed_only = false;

    [[nodiscard]] engine_physics::QueryFilter filter() const {
        return {.exclude = {&self, 1}, .fixed_only = fixed_only};
    }
};

struct Motion {
    Vec3 position;
    Vec3 velocity;
};

struct Outcome {
    Vec3 position;
    Vec3 velocity;
    CharacterGround ground;
};

[[nodiscard]] std::optional<engine_physics::CastHit> sweep(const Walker& walker, Vec3 origin, Vec3 direction,
                                                           float distance) {
    return engine_physics::cast_shape(
        *walker.store,
        {.shape = engine_physics::Shape::capsule(walker.half_height, walker.radius - skin),
         .origin = origin,
         .rotation = {},
         .direction = direction,
         .max_distance = distance},
        walker.filter());
}

struct Surface {
    Vec3 normal;
    float height = 0.0F;  // where it was touched
};

// The walkable surface at a contact: the contact's own, or, on the edge of a step (where the capsule touches at
// a slant), the surface just past the edge.
[[nodiscard]] std::optional<Surface> walkable_surface(const Walker& walker, Vec3 center, Vec3 normal, Vec3 point) {
    if (is_walkable(normal, walker.settings.max_slope_degrees)) {
        return Surface{.normal = normal, .height = point.y};
    }
    const Vec3 away = coresdk_math::normalize_or(Vec3{point.x - center.x, 0.0F, point.z - center.z}, Vec3{});
    const auto hit = engine_physics::cast_ray(
        *walker.store,
        {.origin = point + away * edge_reach + up * edge_reach, .direction = down, .max_distance = edge_reach * 2.0F},
        walker.filter());
    // A distance of 0 means the ray started inside the obstacle: a wall, not a step.
    if (!hit || !(hit->distance > 0.0F) || !is_walkable(hit->normal, walker.settings.max_slope_degrees)) {
        return std::nullopt;
    }
    return Surface{.normal = hit->normal, .height = hit->point.y};
}

enum class ClimbKind : std::uint8_t { Free, Up, Blocked };

struct Climb {
    ClimbKind kind = ClimbKind::Free;
    Vec3 value;  // Up: the new position; Blocked: the obstacle's horizontal normal
};

[[nodiscard]] Climb climb_step(const Walker& walker, Vec3 position, Vec3 horizontal, float dt) {
    const Vec3 direction = coresdk_math::normalize_or(horizontal, Vec3{});
    const float travel = coresdk_math::length(horizontal) * dt;
    const auto ahead = sweep(walker, position, direction, travel + skin * 2.0F);
    if (!ahead) {
        return {};
    }
    const float feet = position.y - walker.half_height - walker.radius;
    // A touch at foot level is the ground itself (for example along its edge), not an obstacle.
    if (is_walkable(ahead->normal, walker.settings.max_slope_degrees) || ahead->point.y <= feet + skin) {
        return {};
    }
    const Climb blocked{.kind = ClimbKind::Blocked,
                        .value = coresdk_math::normalize_or(Vec3{ahead->normal.x, 0.0F, ahead->normal.z}, Vec3{})};
    const float height = walker.settings.max_step_height;
    const auto ceiling = sweep(walker, position, up, height);
    const float rise = ceiling ? ceiling->distance : height;
    const Vec3 raised = position + up * rise;
    const float wanted = coresdk_math::max_of(travel, min_step_forward);
    const auto wall = sweep(walker, raised, direction, wanted);
    const float forward = wall ? wall->distance : wanted;
    if (forward <= skin) {
        return blocked;
    }
    const Vec3 over = raised + direction * forward;
    const auto floor = sweep(walker, over, down, rise + skin);
    if (!floor) {
        return blocked;
    }
    const float lift = rise - floor->distance + skin;
    if (lift <= 0.005F || lift > height + skin) {
        return blocked;
    }
    // The top of the step, not just the part touched, must be within a step of the feet: otherwise a high edge
    // would be climbed a bit each tick.
    const auto surface = walkable_surface(walker, over, floor->normal, floor->point);
    if (!surface || !(surface->height - feet <= height + skin)) {
        return blocked;
    }
    return {.kind = ClimbKind::Up, .value = position + up * lift};
}

[[nodiscard]] Outcome move_character(const Walker& walker, const Motion& motion, float dt) {
    const Outcome airborne{.position = motion.position, .velocity = motion.velocity, .ground = {}};
    // Walking up a slope also moves upwards, so only a grounded character may rise that fast.
    if (motion.velocity.y > rising_speed && !(walker.ground.grounded && walker.ground.normal.y < 0.999F)) {
        return airborne;
    }
    Vec3 position = motion.position;
    Vec3 horizontal{motion.velocity.x, 0.0F, motion.velocity.z};
    if (walker.ground.grounded && !(horizontal == Vec3{})) {
        const Climb climb = climb_step(walker, position, horizontal, dt);
        if (climb.kind == ClimbKind::Up) {
            return {.position = climb.value, .velocity = horizontal, .ground = walker.ground};
        }
        if (climb.kind == ClimbKind::Blocked) {
            // Take the part towards the obstacle out, so it is not climbed.
            const float into = coresdk_math::min_of(coresdk_math::dot(horizontal, climb.value), 0.0F);
            horizontal = horizontal - climb.value * into;
        }
    }
    const float reach = walker.ground.grounded ? walker.settings.max_step_height : landing_probe;
    const auto below = sweep(walker, position, down, skin + reach);
    const auto surface =
        below ? walkable_surface(walker, position, below->normal, below->point) : std::optional<Surface>{};
    if (!below || !surface) {
        return {.position = motion.position, .velocity = {horizontal.x, motion.velocity.y, horizontal.z}, .ground = {}};
    }
    // Stay on the ground when it drops away (a step down, a slope).
    const float gap = below->distance - skin;
    if (walker.ground.grounded && gap > 0.005F) {
        position.y -= gap;
    }
    return {.position = position,
            .velocity = along_surface(horizontal, surface->normal),
            .ground = {.grounded = true, .normal = surface->normal}};
}

}  // namespace

bool is_walkable(Vec3 normal, float max_slope_degrees) {
    return normal.y >= coresdk_math::cosine(max_slope_degrees * (coresdk_math::pi / 180.0F));
}

Vec3 along_surface(Vec3 horizontal, Vec3 normal) {
    const float rise = -(normal.x * horizontal.x + normal.z * horizontal.z) / normal.y;
    return {horizontal.x, rise, horizontal.z};
}

void step_characters(World& world) {
    std::vector<Entity> walkers;
    world.for_each_named_in_name_order<const engine_api::CharacterStepping, const PhysicsLink>(
        [&](Entity entity, const engine_api::CharacterStepping&, const PhysicsLink& link) {
            if (!link.body.is_static() && !world.has<engine_api::RetiredEntity>(entity)) {
                walkers.push_back(entity);
            }
        });
    auto& physics = world.resource<PhysicsScene>().world;
    const float dt = world.resource<engine_api::FixedTime>().timestep_seconds();
    for (const Entity entity : walkers) {
        const engine_physics::BodyId id = world.get<PhysicsLink>(entity).body;
        const engine_physics::MovingBody& body = physics.bodies().moving(id);
        if (body.kind != engine_physics::BodyKind::Character || body.shape.type != engine_physics::ShapeType::Capsule) {
            continue;
        }
        if (!world.has<CharacterGround>(entity)) {
            world.add<CharacterGround>(entity);
        }
        const Walker walker{.store = &physics.bodies(),
                            .settings = world.get<engine_api::CharacterStepping>(entity),
                            .ground = world.get<CharacterGround>(entity),
                            .half_height = body.shape.half_height,
                            .radius = body.shape.radius,
                            .self = id,
                            .fixed_only = world.has<engine_api::Intangible>(entity)};
        Motion motion{.position = body.position, .velocity = body.linear};
        if (const auto* wanted = world.try_get<const engine_api::PhysicsVelocitySet>(entity)) {
            motion.velocity = wanted->value;
        }
        const Outcome outcome = move_character(walker, motion, dt);
        if (!(outcome.position == motion.position)) {
            expect_done(world, physics.set_position(id, outcome.position));
        }
        world.add<CharacterGround>(entity, outcome.ground);
        world.add<engine_api::PhysicsVelocitySet>(entity, engine_api::PhysicsVelocitySet{.value = outcome.velocity});
    }
}

}  // namespace retreat::engine_physics_app
