#include "retreat_engine_core/command_dispatch.hpp"

#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"

namespace retreat::engine_core {

void dispatch_command_line(engine_api::World& world, std::string_view source, std::string_view line) {
    const auto result = engine_api::run_command_line(world, line);
    if (result) {
        return;
    }
    const std::string message = std::string(source) + ": " + result.error().message;
    log_error(world, message);
    fail_running_script(world, message);
}

}  // namespace retreat::engine_core
