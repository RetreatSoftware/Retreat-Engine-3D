// Finite-value checks. A NaN in a body breaks the broad phase's sort (no strict weak ordering) and hashes
// differently on each target, so every value that enters the world is checked here first.
// (Candidate for retreat_coresdk_math `scalar.hpp` when a second library needs it.)
#pragma once

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_physics {

// False for NaN and both infinities.
[[nodiscard]] constexpr bool is_finite(float v) {
    return coresdk_math::abs_of(v) <= 3.4028234663852886e38F;
}
[[nodiscard]] constexpr bool is_finite(coresdk_math::Vec3 v) {
    return is_finite(v.x) && is_finite(v.y) && is_finite(v.z);
}
[[nodiscard]] constexpr bool is_finite(coresdk_math::Quat q) {
    return is_finite(q.x) && is_finite(q.y) && is_finite(q.z) && is_finite(q.w);
}

}  // namespace retreat::engine_physics
