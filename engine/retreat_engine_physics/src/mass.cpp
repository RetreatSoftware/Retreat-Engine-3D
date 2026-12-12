#include "retreat_engine_physics/mass.hpp"

#include <numbers>

namespace retreat::engine_physics {
namespace {

using coresdk_math::Vec3;

constexpr float pi = std::numbers::pi_v<float>;

struct Solid {
    float mass = 0.0F;
    Vec3 inertia;
};

[[nodiscard]] Solid cuboid(Vec3 half) {
    const float mass = 8.0F * half.x * half.y * half.z;
    const float third = mass / 3.0F;
    return {
        .mass = mass,
        .inertia = {third * ((half.y * half.y) + (half.z * half.z)), third * ((half.x * half.x) + (half.z * half.z)),
                    third * ((half.x * half.x) + (half.y * half.y))}};
}

[[nodiscard]] Solid ball(float radius) {
    const float mass = (4.0F / 3.0F) * pi * radius * radius * radius;
    const float each = 0.4F * mass * radius * radius;
    return {.mass = mass, .inertia = {each, each, each}};
}

// A cylinder along Y with a half ball on each end.
[[nodiscard]] Solid capsule(float half_height, float radius) {
    const float r = radius;
    const float h = 2.0F * half_height;
    const float cylinder = pi * r * r * h;
    const float caps = (4.0F / 3.0F) * pi * r * r * r;
    const float along = (cylinder * 0.5F * r * r) + (caps * 0.4F * r * r);
    const float across = (cylinder * ((h * h / 12.0F) + (r * r / 4.0F))) +
                         (caps * ((0.4F * r * r) + (h * h / 4.0F) + (3.0F * h * r / 8.0F)));
    return {.mass = cylinder + caps, .inertia = {across, along, across}};
}

[[nodiscard]] Solid solid_of(const Shape& shape) {
    switch (shape.type) {
        case ShapeType::Cuboid:
            return cuboid(shape.half);
        case ShapeType::Ball:
            return ball(shape.radius);
        case ShapeType::Capsule:
            return capsule(shape.half_height, shape.radius);
    }
    return {};
}

}  // namespace

MassProperties mass_of(const Shape& shape, BodyKind kind) {
    const Solid solid = solid_of(shape);
    MassProperties result;
    result.inverse_mass = 1.0F / solid.mass;
    if (kind != BodyKind::Character) {
        result.inverse_inertia = {1.0F / solid.inertia.x, 1.0F / solid.inertia.y, 1.0F / solid.inertia.z};
    }
    return result;
}

}  // namespace retreat::engine_physics
