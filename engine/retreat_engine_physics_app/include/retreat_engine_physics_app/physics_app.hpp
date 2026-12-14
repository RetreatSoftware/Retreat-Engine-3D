// The physics world in the app. A game or module entity gets a body by adding the contract's `PhysicsBody` (and
// having a unique `Name` and no parent); the engine creates it in the world keyed by that name, steps it in
// FixedUpdate and writes `Transform` and `PhysicsVelocity` back.
//
// FixedUpdate: script line, input.actions, `physics.lifecycle` (retire, purge, create), map_zone.systems (the game
// sets ActiveMapZones), `physics.zones`, physics.control (controllers), `physics.step` (intangibility, character
// stepping, motion requests, the step, readback).
//
// A body is read once: later edits of `PhysicsBody`, the name or the `Transform` do not move it (use
// PhysicsTeleport). Remove a body with `RemovePhysicsBody` (retired.hpp); a despawned entity cannot be rewound.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_physics/world.hpp"

namespace retreat::engine_physics_app {

// On an entity: its body in the physics world.
struct PhysicsLink {
    engine_physics::BodyId body;
};

// Marks a box spawned by `physics.spawn_box` and the like, so `physics.reset` removes exactly those.
struct PhysicsBox {};

struct BodyEntry {
    engine_api::Entity entity;
    engine_physics::BodyId body;
};

struct PhysicsScene {  // NOLINT(bugprone-exception-escape): the implicit move of its vectors may allocate
    engine_physics::World world;
    // Every entity that has a body in `world`. Immutable and shared with snapshots: replaced, never edited.
    std::shared_ptr<const std::vector<BodyEntry>> bodies = std::make_shared<const std::vector<BodyEntry>>();
};

inline constexpr std::string_view physics_lifecycle_system = "physics.lifecycle";
inline constexpr std::string_view physics_zones_system = "physics.zones";
inline constexpr std::string_view physics_step_system = "physics.step";

// Installs the systems, the caster and the commands. Requires `engine_core::install_engine_commands`.
void install_physics_app(engine_api::App& app);

// Creates the body of every entity that has a `PhysicsBody` and none yet, in name order (the lifecycle system does
// this each tick; a client applying server state calls it to create bodies at once).
void create_pending_bodies(engine_api::World& world);

// Removes the bodies whose entity was despawned or lost its `PhysicsBody`, freeing their names (the lifecycle
// system does this each tick; a client that despawns outside a tick does it at once).
void drop_orphaned_bodies(engine_api::World& world);

// Gives the entity the plain mesh of its body's shape, as the spawn commands and a client creating a replicated body
// draw it. `shape_offset` moves the collider only.
void add_body_mesh(engine_api::World& world, engine_api::Entity entity, const engine_api::PhysicsBody& body);

// Copies every moving body's pose and velocity to its entity. Run after anything that changes the physics world
// outside a step (a rewind, a server correction).
void sync_body_readouts(engine_api::World& world);

// A dynamic cube made the way `physics.spawn_box` makes one (replicated, removed by `physics.reset`); the error
// names what is wrong, as a failure of the running command `args`.
[[nodiscard]] std::expected<void, engine_api::CommandError> spawn_physics_box(engine_api::World& world,
                                                                              const engine_api::CommandArgs& args,
                                                                              const std::string& name,
                                                                              coresdk_math::Vec3 position, float size);

// The hash of `state.hash`, and how many bodies it covers (retired ones are not covered).
struct StateHash {
    std::uint64_t value = 0;
    std::size_t bodies = 0;
};
[[nodiscard]] StateHash compute_state_hash(engine_api::World& world);

}  // namespace retreat::engine_physics_app
