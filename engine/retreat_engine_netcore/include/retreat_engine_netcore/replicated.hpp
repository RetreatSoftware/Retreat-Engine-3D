// What a machine has of the replicated state, and how a client writes the server's into its world (port of
// net/body_state.rs and net/module_state.rs). Needs the physics app.
#pragma once

#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include "retreat_engine_api/world.hpp"
#include "retreat_engine_netcore/state_delta.hpp"
#include "retreat_engine_physics_app/pose_history.hpp"

namespace retreat::engine_netcore {

// Every live, moving, replicated body (from the physics world) and every replicated component value. An entity
// whose body does not exist yet is left out whole. A value too large to send is left out and counted in
// `oversized`.
[[nodiscard]] ReplicatedState read_replicated_state(engine_api::World& world, std::size_t* oversized = nullptr);

// What a server records for lag compensation after a tick: every live, moving, replicated body that syncs its pose,
// and every bodyless NetPose entity.
[[nodiscard]] engine_physics_app::PastBodies read_past_bodies(engine_api::World& world);

// Snaps the pose of every replicated body to the wire's steps, after the physics step of every tick of a networked
// app: the server and a predicting client then hold exactly the pose a message carries. Velocities are left alone
// (rounding a resting body's leftover velocity disturbs its contacts); they travel within velocity_tolerance.
void snap_replicated_bodies(engine_api::World& world);

// Values this build can use (type registered, same version, decodable); returns how many were dropped.
[[nodiscard]] std::size_t drop_unusable_values(engine_api::World& world, ReplicatedState& state);

// Makes the world's replicated state equal to `server`: moves, creates and removes bodies, then adds, changes and
// removes component values and the entities made of them. Predicted spawns named in `keep` (the server cannot list
// them yet) are left alone.
void apply_server_state(engine_api::World& world, const ReplicatedState& server, const std::set<std::string>& keep);

// What becomes of an entity this machine retired when the server lists its name again: a predicting client keeps it
// for a rewind (only values revive a bodiless one); one that never rewinds replaces it.
enum class Retired : std::uint8_t { KeptForRewind, Replaced };

// Writes the server's newest values of the entities named in `only` (server-driven ones) into the present: the
// same as apply_server_state for them and nothing else. Returns the entities it despawned, which older rewind
// snapshots still hold.
[[nodiscard]] std::vector<engine_api::Entity> apply_server_driven(engine_api::World& world,
                                                                  const ReplicatedState& server,
                                                                  const std::set<std::string>& only, Retired retired);

}  // namespace retreat::engine_netcore
