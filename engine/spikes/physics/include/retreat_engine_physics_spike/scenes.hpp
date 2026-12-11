#pragma once

// The scenes the tests and the benchmark share.

#include "retreat_engine_physics_spike/world.hpp"

namespace retreat::physics {

/// scripts/verify/physics_boxes.cmds: the sandbox's ground and cube, then its three boxes.
struct BoxesScene {
    World world;
    BodyId crate_top = 0;
    BodyId crate_edge = 0;
    BodyId crate_side = 0;
};
BoxesScene physics_boxes_scene();

/// `count` boxes, balls (with `mixed`) of random sizes in columns above a walled floor.
World box_rain_scene(int count, bool mixed);

}  // namespace retreat::physics
