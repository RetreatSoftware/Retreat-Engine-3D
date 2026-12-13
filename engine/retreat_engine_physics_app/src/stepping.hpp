// The pure parts of character stepping, for the unit tests.
#pragma once

#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_physics_app {

[[nodiscard]] bool is_walkable(coresdk_math::Vec3 normal, float max_slope_degrees);
// The horizontal velocity laid along a surface, keeping its horizontal speed.
[[nodiscard]] coresdk_math::Vec3 along_surface(coresdk_math::Vec3 horizontal, coresdk_math::Vec3 normal);

}  // namespace retreat::engine_physics_app
