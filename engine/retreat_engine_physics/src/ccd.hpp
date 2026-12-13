// The continuous-collision guard of characters (private): the sweep the solver runs after a tick in which a
// character moved farther than its contacts covered.
#pragma once

#include "retreat_engine_physics/body_store.hpp"

namespace retreat::engine_physics {

// The part of `displacement` the character `body` may travel before it would pass into a static body it did not
// already overlap: at a hit only the motion into the surface is cut, so it slides on a floor or along a wall.
// Moving bodies are not considered.
[[nodiscard]] coresdk_math::Vec3 travel_stopped_by_statics(const BodyStore& store, const MovingBody& body,
                                                           coresdk_math::Vec3 displacement);

}  // namespace retreat::engine_physics
