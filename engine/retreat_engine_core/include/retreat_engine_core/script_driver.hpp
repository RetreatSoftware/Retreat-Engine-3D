// Runs a command script on an App to its end with no window and no renderer: the headless native loop a check
// uses, and what the platform layer's `launch` (E3) builds on. One update per fixed tick, as fast as the machine can.
#pragma once

#include <cstdint>
#include <expected>
#include <string>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_core/command_script.hpp"

namespace retreat::engine_core {

struct ScriptRunSummary {
    ScriptProgress::Kind outcome = ScriptProgress::Kind::Passed;
    // `file:line: message` when the script failed.
    std::string failure;
    std::uint64_t updates = 0;
    // FixedTime::tick() at the end.
    std::uint64_t ticks = 0;
    // The app asked to exit (`quit`, or a failure on native) and with which code.
    bool exit_requested = false;
    int exit_code = 0;
};

// Starts the app (finish + Startup) and updates until the script passed or failed, or the app asked to exit, or
// `max_updates` ran (then outcome Failed with a failure that says so). The App must have a CommandScript
// (install_command_script). The error is a registration error from App::finish().
[[nodiscard]] std::expected<ScriptRunSummary, engine_api::AppError> run_script_headless(engine_api::App& app,
                                                                                        std::uint64_t max_updates);

}  // namespace retreat::engine_core
