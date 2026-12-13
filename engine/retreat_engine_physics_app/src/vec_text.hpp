// A vector as the Rust build's `{}` printed it: `[x, y, z]`.
#pragma once

#include <string>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/number_text.hpp"

namespace retreat::engine_physics_app {

[[nodiscard]] inline std::string display(coresdk_math::Vec3 v) {
    return "[" + engine_api::display_number(v.x) + ", " + engine_api::display_number(v.y) + ", " +
           engine_api::display_number(v.z) + "]";
}

}  // namespace retreat::engine_physics_app
