// The FixedUpdate sets of the physics contract, declared once per app.
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_api {

// Declares `map_zone.systems` and `physics.control` (after it, and after `input.actions`). The engine's physics
// calls it; a module's test that orders systems against these sets calls it too. Safe to call more than once.
void add_physics_contract(App& app);

}  // namespace retreat::engine_api
