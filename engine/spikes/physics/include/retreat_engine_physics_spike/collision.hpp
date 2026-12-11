#pragma once

// Narrow phase: contact manifolds between two placed shapes, and distance queries for casts.

#include <array>
#include <cstdint>

#include "retreat_engine_physics_spike/shape.hpp"

namespace retreat::physics {

/// A shape placed in the world; `center` is the shape's own center.
struct Placed {
    Shape shape;
    Vec3 center;
    Quat rotation;
};

struct ContactPoint {
    Vec3 position;              // midway between the two surfaces, world space
    float separation = 0;       // negative when overlapping
    std::uint32_t feature = 0;  // identifies the point between ticks (warm starting)
};

constexpr int max_contact_points = 4;
constexpr std::uint8_t no_axis = 255;

struct Manifold {
    Vec3 normal;  // from A to B
    std::array<ContactPoint, max_contact_points> points{};
    int count = 0;
    std::uint8_t axis = no_axis;  // box-box separating axis chosen (hysteresis), else no_axis
};

/// Fills `out` and returns true when the shapes are closer than `margin`. `previous_axis` is the
/// axis of this pair's last manifold (or no_axis); it is kept unless another is clearly better.
bool collide(const Placed& a, const Placed& b, float margin, std::uint8_t previous_axis, Manifold& out);

/// Distance between the surfaces of two shapes and the direction from `target` to `moving`.
struct Separation {
    float distance = 0;  // negative when overlapping
    Vec3 normal;         // unit, from target towards moving
    Vec3 point;          // on the target's surface
};

/// `moving` is a ball or capsule (a ray is a ball of radius 0); `target` is any shape.
Separation separation_between(const Placed& moving, const Placed& target);

}  // namespace retreat::physics
