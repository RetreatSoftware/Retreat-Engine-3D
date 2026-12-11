// Shape casts, and the character stepping sketch ported from
// crates/retreat_engine/src/character_stepping.rs.

#include "retreat_engine_physics_spike/world.hpp"

namespace retreat::physics {
namespace {

constexpr float skin = 0.02F;
constexpr float landing_probe = 0.03F;
constexpr float rising_speed = 0.5F;
constexpr float edge_reach = 0.03F;
constexpr float min_step_forward = 0.1F;
constexpr float hit_tolerance = 1e-4F;
constexpr int max_cast_iterations = 32;

// Conservative advancement. The distance between two convex shapes along a straight path is
// convex in the path length, so stepping by distance / closing speed never passes the hit.
std::optional<CastHit> cast_against(Placed moving, const Placed& target, Vec3 direction, float max_distance) {
    const Vec3 origin = moving.center;
    float travelled = 0.0F;
    for (int i = 0; i < max_cast_iterations; ++i) {
        moving.center = origin + (direction * travelled);
        const Separation s = separation_between(moving, target);
        if (s.distance <= hit_tolerance) {
            return CastHit{.body = 0, .distance = travelled, .normal = s.normal, .point = s.point};
        }
        const float closing = -dot(direction, s.normal);
        if (closing <= 1e-6F) {
            return std::nullopt;
        }
        travelled += s.distance / closing;
        if (travelled > max_distance) {
            return std::nullopt;
        }
    }
    // Not converged: only slow, grazing approaches get here. Close is a hit; passing beside is not.
    moving.center = origin + (direction * travelled);
    const Separation s = separation_between(moving, target);
    if (s.distance > 100.0F * hit_tolerance) {
        return std::nullopt;
    }
    return CastHit{.body = 0, .distance = travelled, .normal = s.normal, .point = s.point};
}

}  // namespace

std::optional<CastHit> World::cast(const Shape& shape, Vec3 origin, Vec3 direction, float max_distance,
                                   BodyId exclude) const {
    const Placed moving{.shape = shape, .center = origin, .rotation = Quat{}};
    Aabb swept = bounds_of(shape, origin, Quat{});
    const Aabb end = bounds_of(shape, origin + (direction * max_distance), Quat{});
    swept.low = {min_of(swept.low.x, end.low.x), min_of(swept.low.y, end.low.y), min_of(swept.low.z, end.low.z)};
    swept.high = {max_of(swept.high.x, end.high.x), max_of(swept.high.y, end.high.y), max_of(swept.high.z, end.high.z)};
    std::optional<CastHit> best;
    const auto consider = [&](BodyId id) {
        const Placed target = placed(id);
        if (id == exclude || !overlaps(swept, bounds_of(target.shape, target.center, target.rotation))) {
            return;
        }
        std::optional<CastHit> hit = cast_against(moving, target, direction, max_distance);
        if (hit && (!best || hit->distance < best->distance)) {
            hit->body = id;
            best = hit;
        }
    };
    for (BodyId id = 0; id < bodies_.size(); ++id) {
        if (bodies_[id].alive) {
            consider(id);
        }
    }
    for (std::size_t i = 0; i < statics_->size(); ++i) {
        consider(static_bit | static_cast<BodyId>(i));
    }
    return best;
}

void World::step_character(BodyId id) {
    MovingBody& body = bodies_[id];
    if (!body.stepping || body.kind != BodyKind::Character) {
        return;
    }
    const Stepping settings = *body.stepping;
    const Shape probe = Shape::capsule(body.shape.half_height, body.shape.radius - skin);
    const auto sweep = [&](Vec3 origin, Vec3 direction, float distance) {
        return cast(probe, origin, direction, distance, id);
    };
    const auto walkable = [&](Vec3 normal) { return normal.y >= settings.min_ground_normal_y; };

    struct Surface {
        Vec3 normal;
        float height;
    };
    // The contact's own surface, or on the edge of a step the surface just past the edge.
    const auto walkable_surface = [&](Vec3 center, const CastHit& hit) -> std::optional<Surface> {
        if (walkable(hit.normal)) {
            return Surface{.normal = hit.normal, .height = hit.point.y};
        }
        const Vec3 away = normalize_or({hit.point.x - center.x, 0.0F, hit.point.z - center.z}, {});
        const std::optional<CastHit> down =
            cast(Shape::ball(0.0F), hit.point + (away * edge_reach) + Vec3{0.0F, edge_reach, 0.0F}, {0.0F, -1.0F, 0.0F},
                 edge_reach * 2.0F, id);
        // A distance of 0 means the ray started inside the obstacle: a wall, not a step.
        if (down && down->distance > 0.0F && walkable(down->normal)) {
            return Surface{.normal = down->normal, .height = down->point.y};
        }
        return std::nullopt;
    };

    const bool jumping = body.linear.y > rising_speed && !(body.ground.grounded && body.ground.normal.y < 0.999F);
    if (jumping) {
        body.ground = {};
        return;
    }
    Vec3 position = body.center;
    Vec3 horizontal{body.linear.x, 0.0F, body.linear.z};
    const float height = settings.max_step_height;
    if (body.ground.grounded && length_squared(horizontal) > 0.0F) {
        const Vec3 direction = normalize_or(horizontal, {});
        const float travel = length(horizontal) * tick_seconds;
        const std::optional<CastHit> ahead = sweep(position, direction, travel + (skin * 2.0F));
        const float feet = position.y - body.shape.half_height - body.shape.radius;
        // A touch at foot level is the ground itself, not an obstacle.
        if (ahead && !walkable(ahead->normal) && ahead->point.y > feet + skin) {
            const Vec3 wall = normalize_or({ahead->normal.x, 0.0F, ahead->normal.z}, {});
            const std::optional<CastHit> up = sweep(position, {0.0F, 1.0F, 0.0F}, height);
            const float rise = up ? up->distance : height;
            const Vec3 raised = position + Vec3{0.0F, rise, 0.0F};
            const float wanted = max_of(travel, min_step_forward);
            const std::optional<CastHit> forward_hit = sweep(raised, direction, wanted);
            const float forward = forward_hit ? forward_hit->distance : wanted;
            bool climbed = false;
            if (forward > skin) {
                const Vec3 over = raised + (direction * forward);
                if (const auto down = sweep(over, {0.0F, -1.0F, 0.0F}, rise + skin)) {
                    const float lift = rise - down->distance + skin;
                    const std::optional<Surface> surface = walkable_surface(over, *down);
                    // The top of the step, not just the part touched, must be within reach.
                    if (lift > 0.005F && lift <= height + skin && surface && surface->height - feet <= height + skin) {
                        body.center = position + Vec3{0.0F, lift, 0.0F};
                        body.linear = horizontal;
                        climbed = true;
                    }
                }
            }
            if (climbed) {
                return;
            }
            // Take the part towards the obstacle out, so it is not climbed.
            horizontal -= wall * min_of(dot(horizontal, wall), 0.0F);
        }
    }
    const float reach = body.ground.grounded ? height : landing_probe;
    const std::optional<CastHit> below = sweep(position, {0.0F, -1.0F, 0.0F}, skin + reach);
    const std::optional<Surface> surface = below ? walkable_surface(position, *below) : std::nullopt;
    if (!surface) {
        body.linear = {horizontal.x, body.linear.y, horizontal.z};
        body.ground = {};
        return;
    }
    // Stay on the ground when it drops away (a step down, a slope).
    const float gap = below->distance - skin;
    if (body.ground.grounded && gap > 0.005F) {
        position.y -= gap;
    }
    body.center = position;
    const Vec3 normal = surface->normal;
    const float rise = -((normal.x * horizontal.x) + (normal.z * horizontal.z)) / normal.y;
    body.linear = {horizontal.x, rise, horizontal.z};
    body.ground = {.grounded = true, .normal = normal};
}

}  // namespace retreat::physics
