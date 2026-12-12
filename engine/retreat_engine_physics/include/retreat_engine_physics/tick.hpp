// The simulation's fixed timestep and gravity (the Rust build's values).
#pragma once

namespace retreat::engine_physics {

inline constexpr float tick_seconds = 1.0F / 64.0F;
inline constexpr float gravity_y = -9.81F;

}  // namespace retreat::engine_physics
