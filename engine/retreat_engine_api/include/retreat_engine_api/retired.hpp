// Deferred destruction of bodies and replicated entities (port of `retired_bodies.rs`'s contract), so a rollback can
// always restore.
//
// Add RemovePhysicsBody (or RemoveNetEntity for an entity with or without a body) instead of despawning. The engine
// retires it at once: the body leaves the physics world (not simulated, cast against or hashed), the entity gets
// RetiredEntity, and it is despawned only after the rollback window. It keeps its name until then. Systems that must
// ignore removed entities skip those with RetiredEntity.
#pragma once

#include <cstdint>

#include "retreat_engine_api/time.hpp"

namespace retreat::engine_api {

// Fixed ticks a retired entity is kept: the most a client can rewind (the net history length).
inline constexpr std::uint64_t rollback_window_ticks = 512;

struct RemovePhysicsBody {};
struct RemoveNetEntity {};

// Written by the engine: the fixed time (FixedTime::elapsed_ns) of the retiring tick.
struct RetiredEntity {
    DurationNs since_ns = 0;
};

}  // namespace retreat::engine_api
