// Mass of a moving body: density 1 (Rapier's default, as the Rust build), diagonal inertia in local space.
#pragma once

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_physics/shape.hpp"

namespace retreat::engine_physics {

struct MassProperties {
    float inverse_mass = 0.0F;
    coresdk_math::Vec3 inverse_inertia;  // local space, diagonal
};

// A kind of `Character` has its rotation locked (zero inverse inertia).
[[nodiscard]] MassProperties mass_of(const Shape& shape, BodyKind kind);

}  // namespace retreat::engine_physics
