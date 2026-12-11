// The entry point for commands that come from the UI, keys, the browser bridge or other input (not from a script
// line): run the command and report a failure the same way everywhere.
#pragma once

#include <string_view>

#include "retreat_engine_api/world.hpp"

namespace retreat::engine_core {

// Runs `line` like a script line would. `source` says where it came from (`toolbar button "drop_box"`) and prefixes
// the error. On failure it logs the error and, if a script is running (a script pressed the button), fails the
// script too, so a broken button fails its check. `wait` outcomes are ignored: only scripts wait.
void dispatch_command_line(engine_api::World& world, std::string_view source, std::string_view line);

}  // namespace retreat::engine_core
