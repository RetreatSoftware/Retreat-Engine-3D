// The pair-specific narrow phase functions behind `collide` (private to the library).
#pragma once

#include "retreat_engine_physics/narrow_phase.hpp"

namespace retreat::engine_physics {

// Two cuboids. `input.second_internal` is `b`'s mask.
[[nodiscard]] bool collide_box_box(const Placed& a, const Placed& b, const CollideInput& input, Manifold& out);
// Cuboid and ball or capsule; the normal points from the box to the round shape. `internal` is the box's mask.
[[nodiscard]] bool collide_box_round(const Placed& box, const Placed& round, float margin, FaceMask internal,
                                     Manifold& out);
// Two balls or capsules.
[[nodiscard]] bool collide_round_round(const Placed& a, const Placed& b, float margin, Manifold& out);

}  // namespace retreat::engine_physics
