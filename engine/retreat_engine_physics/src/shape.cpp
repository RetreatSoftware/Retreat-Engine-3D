#include "retreat_engine_physics/shape.hpp"

#include "retreat_engine_physics/finite.hpp"

namespace retreat::engine_physics {

using coresdk_math::abs_of;
using coresdk_math::Axes;
using coresdk_math::axes_of;
using coresdk_math::Quat;
using coresdk_math::rotate;
using coresdk_math::Vec3;

Shape Shape::cuboid(Vec3 half_extents) {
    return {.type = ShapeType::Cuboid, .half = half_extents, .radius = 0.0F, .half_height = 0.0F};
}
Shape Shape::ball(float radius) {
    return {.type = ShapeType::Ball, .half = {}, .radius = radius, .half_height = 0.0F};
}
Shape Shape::capsule(float half_height, float radius) {
    return {.type = ShapeType::Capsule, .half = {}, .radius = radius, .half_height = half_height};
}

bool is_valid(const Shape& shape) {
    switch (shape.type) {
        case ShapeType::Cuboid:
            return is_finite(shape.half) && shape.half.x > 0.0F && shape.half.y > 0.0F && shape.half.z > 0.0F;
        case ShapeType::Ball:
            return is_finite(shape.radius) && shape.radius > 0.0F;
        case ShapeType::Capsule:
            return is_finite(shape.radius) && shape.radius > 0.0F && is_finite(shape.half_height) &&
                   shape.half_height >= 0.0F;
    }
    return false;
}

bool overlaps(const Aabb& a, const Aabb& b) {
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y &&
           a.low.z <= b.high.z && b.low.z <= a.high.z;
}

Aabb bounds_of(const Shape& shape, Vec3 center, Quat rotation) {
    Vec3 reach;
    if (shape.type == ShapeType::Ball) {
        reach = {shape.radius, shape.radius, shape.radius};
    } else if (shape.type == ShapeType::Capsule) {
        const Vec3 axis = rotate(rotation, {0.0F, shape.half_height, 0.0F});
        reach = abs_of(axis) + Vec3{shape.radius, shape.radius, shape.radius};
    } else {
        const Axes axes = axes_of(rotation);
        reach = (abs_of(axes.x) * shape.half.x) + (abs_of(axes.y) * shape.half.y) + (abs_of(axes.z) * shape.half.z);
    }
    return {.low = center - reach, .high = center + reach};
}

Aabb grown(const Aabb& box, float amount) {
    const Vec3 by{amount, amount, amount};
    return {.low = box.low - by, .high = box.high + by};
}

}  // namespace retreat::engine_physics
