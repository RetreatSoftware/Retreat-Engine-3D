#include "retreat_engine_physics/world.hpp"

#include <algorithm>
#include <vector>

#include "islands.hpp"
#include "retreat_coresdk_math/float_env.hpp"
#include "retreat_engine_physics/broad_phase.hpp"
#include "solver.hpp"

namespace retreat::engine_physics {

using coresdk_math::Vec3;

namespace {

[[nodiscard]] std::string not_finite_message(const BodyStore& store, std::span<const std::uint32_t> slots) {
    std::vector<std::string> names;
    for (const std::uint32_t slot : slots) {
        names.push_back(store.moving_slots()[slot].key.text());
    }
    std::ranges::sort(names);
    std::string message = "physics step: non-finite values in the island of";
    for (const std::string& name : names) {
        message += " `" + name + "`";
    }
    message +=
        "; these bodies kept their poses and stopped. Find the velocity, position or shape of extreme size "
        "that was given to one of them.";
    return message;
}

}  // namespace

std::expected<BodyId, PhysicsError> World::add(const BodyDesc& desc) {
    auto id = bodies_.add(desc);
    if (id.has_value() && id->is_static()) {
        wake_sleepers_near(*id);
    }
    return id;
}

std::expected<void, PhysicsError> World::remove(BodyId id) {
    if (!id.is_static() && bodies_.is_live(id)) {
        wake_touching(id);
    }
    return bodies_.remove(id);
}

std::expected<void, PhysicsError> World::teleport(BodyId id, Vec3 position) {
    if (const auto moved = bodies_.set_position(id, position); !moved) {
        return moved;
    }
    wake_touching(id);
    const MovingBody& body = bodies_.moving(id);
    return bodies_.write_motion(id, {.position = position,
                                     .rotation = body.rotation,
                                     .linear = {},
                                     .angular = {},
                                     .sleep_time = 0.0F,
                                     .asleep = false});
}

std::expected<void, PhysicsError> World::apply_motion(BodyId id, const Motion& motion) {
    if (id.is_static()) {
        return std::unexpected(PhysicsError::StaticBody);
    }
    if (!bodies_.is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    const MovingBody& body = bodies_.moving(id);
    const Vec3 jump = motion.position - body.position;
    const bool jumped = coresdk_math::dot(jump, jump) > correction_jump * correction_jump;
    Motion applied = motion;
    applied.sleep_time = body.asleep ? 0.0F : body.sleep_time;
    if (motion.asleep) {
        applied.linear = {};
        applied.angular = {};
    }
    if (jumped) {
        wake_touching(id);
    }
    return bodies_.write_motion(id, applied);
}

std::expected<void, PhysicsError> World::set_position(BodyId id, Vec3 position) {
    return bodies_.set_position(id, position);
}

std::expected<void, PhysicsError> World::set_linear_velocity(BodyId id, Vec3 linear) {
    return bodies_.set_linear_velocity(id, linear);
}

std::expected<void, PhysicsError> World::add_linear_velocity(BodyId id, Vec3 change) {
    if (id.is_static()) {
        return std::unexpected(PhysicsError::StaticBody);
    }
    if (!bodies_.is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    return bodies_.set_linear_velocity(id, bodies_.moving(id).linear + change);
}

std::expected<void, PhysicsError> World::set_angular_velocity(BodyId id, Vec3 angular) {
    return bodies_.set_angular_velocity(id, angular);
}

std::expected<void, PhysicsError> World::set_intangible(BodyId id, bool intangible) {
    if (!bodies_.is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    if (bodies_.is_intangible(id) == intangible) {
        return {};
    }
    if (const auto set = bodies_.set_intangible(id, intangible); !set) {
        return set;
    }
    wake_touching(id);
    bodies_.wake(id);
    if (id.is_static() && bodies_.static_flags(id) == 0) {
        wake_sleepers_near(id);
    }
    return {};
}

std::expected<void, PhysicsError> World::set_disabled(BodyId id, bool disabled) {
    const std::uint8_t before = bodies_.is_live(id) ? bodies_.static_flags(id) : std::uint8_t{0};
    if (const auto set = bodies_.set_disabled(id, disabled); !set) {
        return set;
    }
    if (bodies_.static_flags(id) == before) {
        return {};
    }
    wake_touching(id);
    if (bodies_.static_flags(id) == 0) {
        wake_sleepers_near(id);
    }
    return {};
}

std::expected<void, PhysicsError> World::retire(BodyId id) {
    if (const auto retired = bodies_.retire(id); !retired) {
        return retired;
    }
    wake_touching(id);
    return {};
}

std::expected<void, PhysicsError> World::release(BodyId id) {
    return bodies_.release(id);
}

void World::wake_touching(BodyId body) {
    std::vector<BodyId> touched;
    contacts_.forget_body(body, touched);
    for (const BodyId other : touched) {
        bodies_.wake(other);
    }
}

// A static body that appears (added, or tangible again) under or inside a sleeper: sleepers have no pairs
// with statics, so nothing else would ever notice it.
void World::wake_sleepers_near(BodyId fixed_body) {
    const StaticBody& fixed = bodies_.static_body(fixed_body);
    const Aabb box = grown(bounds_of(fixed.shape, fixed.center, fixed.rotation), BroadPhaseSettings{}.contact_margin);
    const auto slots = bodies_.moving_slots();
    for (std::uint32_t slot = 0; slot < slots.size(); ++slot) {
        const MovingBody& body = slots[slot];
        if (body.alive && body.asleep && overlaps(bounds_of(body.shape, body.center(), body.rotation), box)) {
            bodies_.wake(bodies_.moving_id(slot));
        }
    }
}

std::expected<StepStats, StepError> World::step() {
    if (const auto environment = coresdk_math::check_float_environment(); !environment) {
        return std::unexpected(
            StepError{.code = StepErrorCode::FloatEnvironment, .message = coresdk_math::describe(environment.error())});
    }
    const BroadPhaseSettings settings;
    const std::vector<BodyPair> pairs = find_pairs(bodies_, settings);
    contacts_.update(bodies_, pairs, settings);
    const std::vector<std::uint32_t> roots = island_roots(bodies_, contacts_.contacts());
    wake_islands(bodies_, roots);
    const SolveResult solved = solve(bodies_, contacts_.contacts_for_solver(), roots);
    const std::uint32_t awake = update_sleep(bodies_, roots);
    if (!solved.not_finite.empty()) {
        return std::unexpected(
            StepError{.code = StepErrorCode::NotFinite, .message = not_finite_message(bodies_, solved.not_finite)});
    }
    return StepStats{.pairs = static_cast<std::uint32_t>(pairs.size()),
                     .contacts = static_cast<std::uint32_t>(contacts_.contacts().size()),
                     .constraints = solved.constraints,
                     .awake = awake};
}

}  // namespace retreat::engine_physics
