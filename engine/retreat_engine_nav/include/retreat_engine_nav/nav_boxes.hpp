// The boxes a navigation grid is built from, read from a world (port of `nav_boxes_from_world`).
#pragma once

#include <vector>

#include "retreat_engine_api/world.hpp"
#include "retreat_engine_nav/nav_grid.hpp"

namespace retreat::engine_nav {

// The world box of every fixed cuboid PhysicsBody that has a Transform and is not retired (rotated ones as the box
// around their corners), in name order. Unnamed entities are skipped: they never become bodies.
[[nodiscard]] std::vector<NavBox> nav_boxes_from_world(engine_api::World& world);

}  // namespace retreat::engine_nav
