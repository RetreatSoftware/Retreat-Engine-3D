// Where the engine writes the lines a check reads: script failures (`file:line: message`), command failures, notes.
// A resource, so a test reads what happened and the platform layer (E3) can send it to the console or the browser.
// Native default: echoed to stderr as well.
#pragma once

#include <deque>
#include <string>
#include <string_view>

#include "retreat_engine_api/world.hpp"

namespace retreat::engine_core {

struct EngineLog {  // NOLINT(bugprone-exception-escape): the implicit move of std::deque may allocate
    // The newest lines, in order: "INFO <text>" or "ERROR <text>". At most `max_lines` are kept, so a server or bot
    // that runs for days does not grow without limit.
    std::deque<std::string> lines;
    std::size_t max_lines = 1024;
    // Also write each line to stderr (a check's process output). Tests that expect errors turn it off.
    bool echo_to_stderr = true;
    // Written before each echoed line, so the lines of several apps in one process (bots) can be told apart.
    std::string echo_prefix;
};

void log_info(engine_api::World& world, std::string_view text);
void log_error(engine_api::World& world, std::string_view text);

}  // namespace retreat::engine_core
