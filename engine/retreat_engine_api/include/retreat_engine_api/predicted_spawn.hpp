// Entities a client creates before the server does: a projectile made by the player's own fire command (port of
// `predicted_spawn.rs`). In the command, which runs on the shooter's client at once and on the server when the input
// arrives, create the entity with spawn_predicted instead of World::spawn_named and add its components.
//
// What the engine guarantees: both machines give it the name `<kind>/<owner>/<input tick>/<n>`, from the input that
// made it, so they are one entity. The client keeps one Entity from the prediction on, though rewinds replay the
// spawn. While the server has not run that input, states without the entity do not remove it; once the server ran
// inputs prediction_reorder_ticks past it and still has no such entity, it is removed.
//
// Rules: no PhysicsBody (bodies are not predicted this way). Add at least one registered NetState component. The
// command creates its entities in the same order on both machines. A replay adds the components again.
#pragma once

#include <cstdint>
#include <string_view>

#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

// How far past a predicted spawn's input tick the server must have run inputs before a missing entity counts as
// refused (room for reordered late inputs).
inline constexpr std::uint64_t prediction_reorder_ticks = 8;

// On an entity made by spawn_predicted from a player's input (the engine reads it).
struct PredictedSpawn {
    std::uint64_t input_tick = 0;
    bool confirmed = false;  // the server has listed it: from then on the server decides whether it exists
};

// Creates (or, in a replay, re-creates) a predicted entity. `kind` is one word, the start of its name.
[[nodiscard]] Entity spawn_predicted(World& world, std::string_view kind);

}  // namespace retreat::engine_api
