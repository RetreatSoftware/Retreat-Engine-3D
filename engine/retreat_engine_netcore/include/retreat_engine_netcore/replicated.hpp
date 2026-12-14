// What a machine has of the replicated state, and how a client writes the server's into its world (port of
// net/body_state.rs and net/module_state.rs). Needs the physics app.
#pragma once

#include <cstddef>
#include <set>
#include <string>

#include "retreat_engine_api/world.hpp"
#include "retreat_engine_netcore/state_delta.hpp"

namespace retreat::engine_netcore {

// Every live, moving, replicated body (from the physics world) and every replicated component value. An entity
// whose body does not exist yet is left out whole. A value too large to send is left out and counted in
// `oversized`.
[[nodiscard]] ReplicatedState read_replicated_state(engine_api::World& world, std::size_t* oversized = nullptr);

// Values this build can use (type registered, same version, decodable); returns how many were dropped.
[[nodiscard]] std::size_t drop_unusable_values(engine_api::World& world, ReplicatedState& state);

// Makes the world's replicated state equal to `server`: moves, creates and removes bodies, then adds, changes and
// removes component values and the entities made of them. Predicted spawns named in `keep` (the server cannot list
// them yet) are left alone.
void apply_server_state(engine_api::World& world, const ReplicatedState& server, const std::set<std::string>& keep);

}  // namespace retreat::engine_netcore
