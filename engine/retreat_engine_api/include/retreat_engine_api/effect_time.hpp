// When a one-shot effect or sound asked for by the simulation is due, and how long its id is remembered. Shared by
// sound events (sound.hpp) and the visual effects of task R6 (Rust: visual_effects.rs).
#pragma once

#include <cstdint>

namespace retreat::engine_api {

enum class EffectTime : std::uint8_t {
    // At once.
    Present,
    // When the client's view of the past (NetViewTick) reaches the tick that asked: for things drawn in the past.
    RemoteView
};

// Live ticks an id is remembered, longer than any rewind.
inline constexpr std::uint64_t effect_memory_ticks = 1024;

}  // namespace retreat::engine_api
