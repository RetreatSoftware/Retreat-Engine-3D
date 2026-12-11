// Installs what every Retreat app has before any game or module: the command layer, pending work, the log, the
// exit request and the seeded RNG. Explicit, like every install function (no static registration).
#pragma once

#include <cstdint>

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_core {

// Inserts EngineLog, AppExitRequest, PendingCommandWork, SimulationRng and SimulationSeed (from `seed`, the
// `--seed` option) and registers the built-in commands. Once per App (install id `engine.commands`).
void install_engine_commands(engine_api::App& app, std::uint64_t seed);

}  // namespace retreat::engine_core
