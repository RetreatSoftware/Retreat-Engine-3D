#pragma once

#include "retreat_engine_physics_spike/collision.hpp"

namespace retreat::physics {

bool collide_box_box(const Placed& a, const Placed& b, float margin, std::uint8_t previous_axis, Manifold& out);
bool collide_box_round(const Placed& box, const Placed& round, float margin, Manifold& out);
bool collide_round_round(const Placed& a, const Placed& b, float margin, Manifold& out);

}  // namespace retreat::physics
