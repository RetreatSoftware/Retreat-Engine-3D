// Rewind: client prediction keeps a snapshot per tick, restores one and replays.
//
// A snapshot holds the physics world (a value), which entities have bodies, the shared RNG, the tick number and
// every registered rollback component (rollback.hpp). Transforms and velocities are read back from the world. The
// frame overstep is never restored ("a rewind restores simulation time, never frame time").
#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "retreat_engine_api/rollback.hpp"
#include "retreat_engine_api/simulation_rng.hpp"
#include "retreat_engine_physics_app/physics_app.hpp"

namespace retreat::engine_physics_app {

// An entity described but without a body at the capture: the body is made from these later.
struct PendingPose {
    engine_api::Entity entity;
    engine_api::Transform transform;
    std::optional<engine_api::PhysicsVelocity> velocity;
};

// An entity with replicated state at the capture (`NetState`), so a restore can tell the ones made or lost since.
struct StateEntity {
    engine_api::Entity entity;
    std::string name;
    bool retired = false;  // already retired then: it may be purged since
};

struct PhysicsSnapshot {  // NOLINT(bugprone-exception-escape): the implicit move of its vectors may allocate
    engine_physics::World world;
    std::shared_ptr<const std::vector<BodyEntry>> bodies;
    std::vector<engine_api::Entity> described;  // every entity that had a PhysicsBody, with or without a body
    std::vector<PendingPose> pending;
    engine_api::SimulationRng rng;
    std::uint64_t tick = 0;
    engine_api::ComponentsSnapshot components;
    std::vector<StateEntity> states;  // sorted by entity bits
    // Every named entity then, sorted: tells "spawned since" (despawned by a restore) from "got its first
    // replicated component since" (only the component goes).
    std::vector<std::uint32_t> named;
};

struct RollbackError {  // NOLINT(bugprone-exception-escape): the implicit move of its strings may allocate
    // Names of bodies whose entity was despawned, or lost its PhysicsBody, since the capture; sorted.
    std::vector<std::string> despawned;
    std::string message;
};

[[nodiscard]] PhysicsSnapshot capture_physics(engine_api::World& world);

// Puts the world back. Bodies and replicated entities spawned since are despawned (a predicted spawn is retired
// instead, so the replay takes the same entity again) and retired ones come back. Refused, changing nothing, when a
// body or replicated entity of the snapshot was despawned (or a body lost its PhysicsBody) since. A static body that
// was already retired at the capture may be gone (purged), and so may an entity in `removed_on_purpose` (a network
// client drops server-driven entities outside its rewinds).
[[nodiscard]] std::expected<void, RollbackError> restore_physics(
    engine_api::World& world, const PhysicsSnapshot& snapshot,
    std::span<const engine_api::Entity> removed_on_purpose = {});

}  // namespace retreat::engine_physics_app
