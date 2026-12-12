// Plain types of the narrow phase: a placed shape, a contact manifold, and the mask of a static box's internal
// faces. No behavior here; `narrow_phase.hpp` fills a Manifold, `contact_cache.hpp` keeps one per pair.
#pragma once

#include <array>
#include <cstdint>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_physics/shape.hpp"

namespace retreat::engine_physics {

// A shape placed in the world; `center` is the shape's own center.
struct Placed {
    Shape shape;
    coresdk_math::Vec3 center;
    coresdk_math::Quat rotation;
};

// One bit per face of a box in its local frame: see `face_bit`. A set face is "internal": another static box
// covers it completely, so no contact may point out of it (`internal_faces.hpp`, the tiled-floor seam fix).
using FaceMask = std::uint8_t;

// The bit of the face on `axis` (0 x, 1 y, 2 z) whose outward direction is positive or negative.
[[nodiscard]] constexpr FaceMask face_bit(int axis, bool negative) {
    return static_cast<FaceMask>(1U << static_cast<unsigned>((axis * 2) + (negative ? 1 : 0)));
}

struct ContactPoint {
    coresdk_math::Vec3 position;  // midway between the two surfaces, world space
    float separation = 0.0F;      // negative when overlapping
    std::uint32_t feature = 0;    // identifies the point between ticks (warm starting)
};

inline constexpr int max_contact_points = 4;
inline constexpr std::uint8_t no_axis = 255;

struct Manifold {
    coresdk_math::Vec3 normal;  // unit, from the first shape to the second
    std::array<ContactPoint, max_contact_points> points{};
    int count = 0;
    // Box-box: the separating axis chosen (0-14 in bits 0-6, bit 7 set when it points against its canonical
    // direction), kept for hysteresis. Otherwise no_axis.
    std::uint8_t axis = no_axis;
};

}  // namespace retreat::engine_physics
