#include "retreat_engine_core/engine_log.hpp"

#include <print>

namespace retreat::engine_core {

namespace {

void write_line(engine_api::World& world, std::string_view level, std::string_view text) {
    auto& log = world.init_resource<EngineLog>();
    std::string line(level);
    line += ' ';
    line += text;
    if (log.echo_to_stderr) {
        std::println(stderr, "{}{}", log.echo_prefix, line);
    }
    log.lines.push_back(std::move(line));
    while (log.lines.size() > log.max_lines) {
        log.lines.pop_front();
    }
}

}  // namespace

void log_info(engine_api::World& world, std::string_view text) {
    write_line(world, "INFO", text);
}

void log_error(engine_api::World& world, std::string_view text) {
    write_line(world, "ERROR", text);
}

}  // namespace retreat::engine_core
