// Shapes and body kinds (mirror retreat_engine_api/src/physics_body.rs) and world-space bounds.
#pragma once

#include <cstdint>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_physics {

enum class BodyKind : std::uint8_t { Dynamic, Fixed, Character };
enum class ShapeType : std::uint8_t { Cuboid, Ball, Capsule };

// Cuboid: `half` holds the half extents. Ball: `radius`. Capsule (upright Y axis in local space):
// `half_height` of the cylinder part and `radius`.
struct Shape {
    ShapeType type = ShapeType::Cuboid;
    coresdk_math::Vec3 half{0.5F, 0.5F, 0.5F};
    float radius = 0.0F;
    float half_height = 0.0F;

    [[nodiscard]] static Shape cuboid(coresdk_math::Vec3 half_extents);
    [[nodiscard]] static Shape ball(float radius);
    [[nodiscard]] static Shape capsule(float half_height, float radius);
};

// True when every size of the shape is finite and positive (a capsule's half height may be 0).
[[nodiscard]] bool is_valid(const Shape& shape);

struct Aabb {
    coresdk_math::Vec3 low;
    coresdk_math::Vec3 high;

    Aabb() = default;
    Aabb(coresdk_math::Vec3 low_corner, coresdk_math::Vec3 high_corner) : low(low_corner), high(high_corner) {}
};

// Touching boxes overlap. NaN coordinates never overlap anything.
[[nodiscard]] bool overlaps(const Aabb& a, const Aabb& b);

// The world bounds of a shape whose center is at `center`.
[[nodiscard]] Aabb bounds_of(const Shape& shape, coresdk_math::Vec3 center, coresdk_math::Quat rotation);

// `box` grown by `amount` on every side.
[[nodiscard]] Aabb grown(const Aabb& box, float amount);

}  // namespace retreat::engine_physics
