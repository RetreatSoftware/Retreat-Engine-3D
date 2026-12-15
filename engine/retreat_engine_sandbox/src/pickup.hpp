// A demo of what a loot module uses for its pickups (port of sandbox/src/pickup.rs): a synced entity without a
// physics body, placed by its NetPose, dressed on every machine from synced state (late joiners too), turning and
// bobbing, and hidden while taken.
//
// - `sandbox.pickup_spawn <name> <x> <y> <z>`
// - `sandbox.pickup_set <name> <available|taken>`
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::sandbox {

void install_pickup(engine_api::App& app);

}  // namespace retreat::sandbox
