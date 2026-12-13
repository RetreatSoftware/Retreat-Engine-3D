// The cast kernels (private): one ray or swept shape against one placed shape. Pure functions; `query.cpp`
// chooses the candidates. `direction` is a unit vector, `max_distance` finite and not negative.
#pragma once

#include <optional>

#include "retreat_engine_physics/contact.hpp"

namespace retreat::engine_physics {

struct ShapeHit {
    float distance = 0.0F;
    coresdk_math::Vec3 point;   // on the target
    coresdk_math::Vec3 normal;  // out of the target; zero when unknown (a ray starting inside)
};

[[nodiscard]] std::optional<ShapeHit> cast_ray_against(const Placed& target, coresdk_math::Vec3 origin,
                                                       coresdk_math::Vec3 direction, float max_distance);

// `moving` is placed at the cast's origin.
[[nodiscard]] std::optional<ShapeHit> cast_shape_against(const Placed& moving, const Placed& target,
                                                         coresdk_math::Vec3 direction, float max_distance);

}  // namespace retreat::engine_physics
