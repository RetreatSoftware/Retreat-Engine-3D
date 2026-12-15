// `sandbox.drop_box` (port of sandbox/src/drop_box.rs): drops a box at a random spot above the cube. The toolbar's
// "Drop box" button and key B run it. Spot and size come from SimulationRng, so a script with the same seed drops the
// same boxes.
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::sandbox {

// Requires the physics app (install_physics_app).
void install_drop_box(engine_api::App& app);

}  // namespace retreat::sandbox
