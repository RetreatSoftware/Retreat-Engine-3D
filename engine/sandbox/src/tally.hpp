// A demo of a command clients may send (port of sandbox/src/tally.rs): named counters. `sandbox.tally_add <name>
// <amount>`, `assert.tally <name> <total>`, `assert.tally_absent <name>`. A client predicts its own adds; seeing
// other players' adds needs replication (migration task N3).
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::sandbox {

void install_tally(engine_api::App& app);

}  // namespace retreat::sandbox
