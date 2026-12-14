// The physics world: bodies, contacts and the fixed step.
//
// A plain value: **copying it is a snapshot**, assigning the copy back is a restore, and stepping a restored
// world gives the same bits. There is no other state (no globals, nothing outside this value). Nothing in it
// depends on the order bodies were added: two worlds holding the same bodies solve alike.
//
// Callers that apply several velocity requests in one tick (set, then add) do so in body-name order.
#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>

#include "retreat_engine_physics/body_store.hpp"
#include "retreat_engine_physics/contact_cache.hpp"
#include "retreat_engine_physics/fnv1a.hpp"

namespace retreat::engine_physics {

struct StepStats {
    std::uint32_t pairs = 0;        // broad-phase pairs
    std::uint32_t contacts = 0;     // contacts in the cache, resting ones included
    std::uint32_t constraints = 0;  // contacts solved
    std::uint32_t awake = 0;        // moving bodies awake after the step
};

enum class StepErrorCode : std::uint8_t {
    FloatEnvironment,  // the thread's floating-point mode would change results; nothing was stepped
    NotFinite,         // some bodies got non-finite values; their islands kept their poses, at rest
};

struct StepError {
    StepErrorCode code = StepErrorCode::NotFinite;
    std::string message;
};

class World {
public:
    // A corrected pose further than this from the predicted one drops the body's contacts and wakes what it touched.
    static constexpr float correction_jump = 0.02F;

    // Adds a body (errors as `BodyStore::add`). A static body wakes the sleepers it touches.
    [[nodiscard]] std::expected<BodyId, PhysicsError> add(const BodyDesc& desc);
    // Removes a moving body and wakes what it touched. Errors: UnknownBody, StaticBody.
    [[nodiscard]] std::expected<void, PhysicsError> remove(BodyId id);
    // Puts a moving body at `position` at rest, without contacts; what rested on it wakes.
    [[nodiscard]] std::expected<void, PhysicsError> teleport(BodyId id, coresdk_math::Vec3 position);

    // Moves a moving body and wakes it, keeping its velocity and contacts (a character climbing a step).
    [[nodiscard]] std::expected<void, PhysicsError> set_position(BodyId id, coresdk_math::Vec3 position);

    // Writes a server's pose, velocity and sleeping flag (a client correction). Keeps the cached impulses unless
    // the body moved further than correction_jump, so a resting pile is not disturbed by every correction.
    // `motion.sleep_time` is ignored: an asleep body is at rest, an awake one keeps its own count.
    [[nodiscard]] std::expected<void, PhysicsError> apply_motion(BodyId id, const Motion& motion);

    // Velocity writes wake the body. Errors as `BodyStore`.
    [[nodiscard]] std::expected<void, PhysicsError> set_linear_velocity(BodyId id, coresdk_math::Vec3 linear);
    [[nodiscard]] std::expected<void, PhysicsError> add_linear_velocity(BodyId id, coresdk_math::Vec3 change);
    [[nodiscard]] std::expected<void, PhysicsError> set_angular_velocity(BodyId id, coresdk_math::Vec3 angular);

    // An intangible body meets only static bodies that are not intangible (`physics.set_intangible`).
    // Writing the value it already has changes nothing.
    [[nodiscard]] std::expected<void, PhysicsError> set_intangible(BodyId id, bool intangible);

    // Static bodies only (`BodyStore`): a map zone switched off or on. Sleepers on it or near it wake.
    [[nodiscard]] std::expected<void, PhysicsError> set_disabled(BodyId id, bool disabled);
    // Removes a static body from the simulation, casts and `state.hash`; its key stays taken until `release`.
    // (A moving body is removed with `remove`; a copy of the world brings either back.)
    [[nodiscard]] std::expected<void, PhysicsError> retire(BodyId id);
    [[nodiscard]] std::expected<void, PhysicsError> release(BodyId id);

    // One fixed tick of `tick_seconds`.
    [[nodiscard]] std::expected<StepStats, StepError> step();

    [[nodiscard]] const BodyStore& bodies() const {
        return bodies_;
    }
    // In solve order; points into the world, valid until it next changes.
    [[nodiscard]] std::span<const Contact> contacts() const {
        return contacts_.contacts();
    }

    // Every body's name and exact pose (origin, rotation) in name order, as the Rust `state.hash`.
    void hash_state(Fnv1a64& hash) const;
    [[nodiscard]] std::uint64_t state_hash() const;
    // Every bit that affects the future: velocities, sleep state, flags and cached impulses too.
    [[nodiscard]] std::uint64_t full_hash() const;

private:
    void wake_touching(BodyId body);  // and drop its contacts
    void wake_sleepers_near(BodyId fixed_body);

    BodyStore bodies_;
    ContactCache contacts_;
};

}  // namespace retreat::engine_physics
