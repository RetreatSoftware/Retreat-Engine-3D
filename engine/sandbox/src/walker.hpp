// A demo character controller (port of sandbox/src/walker.rs without looks and combat): analog input sent as a
// command line per tick, an upright character body that climbs steps and slopes, and a velocity the game sets.
//
// - `sandbox.walker_spawn <x> <z>`: the sender's character (`walker_<client id>`, or `walker_local`).
// - `sandbox.walker_input <move_x> <move_z> <yaw> <jump 0|1>`: the sender's input for a tick.
// - Keys W A S D (axes `walk_x`, `walk_z`), Space (`walk_jump`), mouse look turns.
// Seeing other players' walkers needs replication (migration task N3).
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::sandbox {

// Requires the physics app (install_physics_app).
void install_walker(engine_api::App& app);

}  // namespace retreat::sandbox
