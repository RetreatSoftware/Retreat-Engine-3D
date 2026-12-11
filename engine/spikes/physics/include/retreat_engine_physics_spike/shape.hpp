#pragma once

// Shapes and body kinds, mirroring retreat_engine_api/src/physics_body.rs.

#include <cstdint>

#include "retreat_engine_physics_spike/math.hpp"

namespace retreat::physics {

enum class BodyKind : std::uint8_t { Dynamic, Fixed, Character };
enum class ShapeType : std::uint8_t { Cuboid, Ball, Capsule };

/// Cuboid: `half` holds the half extents. Ball: `radius`. Capsule (upright Y axis in local space):
/// `half_height` of the cylinder part and `radius`.
struct Shape {
    ShapeType type = ShapeType::Cuboid;
    Vec3 half{0.5F, 0.5F, 0.5F};
    float radius = 0.0F;
    float half_height = 0.0F;

    static Shape cuboid(Vec3 half_extents) {
        return {ShapeType::Cuboid, half_extents, 0.0F, 0.0F};
    }
    static Shape ball(float r) {
        return {ShapeType::Ball, {}, r, 0.0F};
    }
    static Shape capsule(float half_h, float r) {
        return {ShapeType::Capsule, {}, r, half_h};
    }
};

struct Aabb {
    Vec3 low;
    Vec3 high;
};

inline bool overlaps(const Aabb& a, const Aabb& b) {
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y &&
           a.low.z <= b.high.z && b.low.z <= a.high.z;
}

/// World bounds of a shape at `position` / `rotation`.
inline Aabb bounds_of(const Shape& shape, Vec3 position, Quat rotation) {
    Vec3 reach;
    if (shape.type == ShapeType::Ball) {
        reach = {shape.radius, shape.radius, shape.radius};
    } else if (shape.type == ShapeType::Capsule) {
        const Vec3 axis = rotate(rotation, {0.0F, shape.half_height, 0.0F});
        reach = abs(axis) + Vec3{shape.radius, shape.radius, shape.radius};
    } else {
        const Axes a = axes_of(rotation);
        reach = (abs(a.x) * shape.half.x) + (abs(a.y) * shape.half.y) + (abs(a.z) * shape.half.z);
    }
    return {position - reach, position + reach};
}

}  // namespace retreat::physics
