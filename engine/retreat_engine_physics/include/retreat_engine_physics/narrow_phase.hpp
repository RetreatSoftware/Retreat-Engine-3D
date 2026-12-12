// The narrow phase: the contact manifold of two placed shapes, for every pair of cuboid, ball and capsule.
// Pure functions of their arguments (no state): the hysteresis axis of the pair is passed in.
#pragma once

#include "retreat_engine_physics/contact.hpp"

namespace retreat::engine_physics {

struct CollideInput {
    float margin = 0.0F;                   // contacts are reported up to this separation (speculative)
    std::uint8_t previous_axis = no_axis;  // `Manifold::axis` of this pair's last manifold
    FaceMask second_internal = 0;          // internal faces of the second shape (a static box), else 0
};

// Fills `out` and returns true when the shapes are closer than `input.margin`. The normal points from `first`
// to `second`. The order matters (box-box prefers the first box's faces): the caller orients pairs by rank.
[[nodiscard]] bool collide(const Placed& first, const Placed& second, const CollideInput& input, Manifold& out);

}  // namespace retreat::engine_physics
