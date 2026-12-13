// The `net.*` commands (port of net/commands.rs), registered in every app so a script reads the same in single
// player: `net.send <command line...>`, `net.identify <token>`, `net.status`, `net.stats`, `assert.net_joined`,
// `assert.net_clients <count>`, `assert.net_player <client id> <player id>`,
// `assert.net_bytes_below <sent|received> <bytes>`, `assert.net_late_inputs_at_most <count>`,
// `assert.net_refusals_at_most <count>`. Corrections, bodies and states come with replication (task N3), tick time
// and input wait with pacing (task N5).
//
// Counters only grow, so a script puts the assert after the play it measures. On a real network late inputs depend
// on timing: assert a generous bound there, an exact 0 only in the in-process harness.
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_netcore {

// Registers the net contract and the commands.
void install_net_commands(engine_api::App& app);

}  // namespace retreat::engine_netcore
