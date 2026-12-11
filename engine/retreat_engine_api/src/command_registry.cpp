#include "retreat_engine_api/command_registry.hpp"

#include <algorithm>
#include <utility>

#include "retreat_engine_api/error.hpp"

namespace retreat::engine_api {

namespace {

bool has_whitespace(std::string_view text) {
    return std::ranges::any_of(
        text, [](char character) { return character == ' ' || (character >= '\t' && character <= '\r'); });
}

// Clears the registry's "a command is running" flag on every way out, exceptions included.
class RunningGuard {
public:
    explicit RunningGuard(bool& flag) : flag_(flag) {
        flag_ = true;
    }
    RunningGuard(const RunningGuard&) = delete;
    RunningGuard& operator=(const RunningGuard&) = delete;
    ~RunningGuard() {
        flag_ = false;
    }

private:
    bool& flag_;
};

}  // namespace

void CommandRegistry::add(std::string_view id, std::string_view usage, CommandHandler handler) {
    if (id.empty() || has_whitespace(id)) {
        throw FatalError("CommandRegistry::add: invalid command id `" + std::string(id) +
                         "`; an id is one word like `area.verb`");
    }
    if (handler == nullptr) {
        throw FatalError("CommandRegistry::add: command `" + std::string(id) + "` has no handler function");
    }
    if (running_) {
        throw FatalError("CommandRegistry::add: command `" + std::string(id) +
                         "` registered while a command runs; register commands in install_<module>(App&)");
    }
    if (commands_.contains(id)) {
        throw FatalError("CommandRegistry::add: command `" + std::string(id) +
                         "` is registered twice; command ids must be unique (search the code for `\"" +
                         std::string(id) + "\"`)");
    }
    commands_.emplace(std::string(id), Entry{.usage = std::string(usage), .handler = handler});
}

bool CommandRegistry::contains(std::string_view id) const {
    return commands_.contains(id);
}

std::vector<std::string> CommandRegistry::ids() const {
    std::vector<std::string> ids;
    ids.reserve(commands_.size());
    for (const auto& [id, entry] : commands_) {
        ids.push_back(id);
    }
    return ids;
}

std::string CommandRegistry::usage_of(std::string_view id) const {
    const auto found = commands_.find(id);
    return found == commands_.end() ? std::string() : found->second.usage;
}

CommandResult CommandRegistry::execute(World& world, ParsedCommandLine line) {
    if (running_) {
        throw FatalError("run_command_line: called from inside a command handler (`" + line.id +
                         "`); a command must not run another command. Defer it to the next system, as UI does");
    }
    const auto found = commands_.find(line.id);
    if (found == commands_.end()) {
        return std::unexpected(unknown_command_error(line.id, ids()));
    }
    const CommandArgs args(std::move(line.id), found->second.usage, std::move(line.args));
    const RunningGuard guard(running_);
    return found->second.handler(world, args);
}

void register_command(App& app, std::string_view id, std::string_view usage, CommandHandler handler) {
    if (app.is_finished()) {
        throw FatalError("register_command: command `" + std::string(id) +
                         "` registered after App::finish(); register commands in install_<module>(App&)");
    }
    app.world().init_resource<CommandRegistry>().add(id, usage, handler);
}

CommandResult run_command_line(World& world, std::string_view line) {
    auto parsed = parse_command_line(line);
    if (!parsed) {
        return CommandOutcome::proceed();
    }
    auto* const registry = world.try_resource<CommandRegistry>();
    if (registry == nullptr) {
        throw FatalError(
            "run_command_line: the world has no CommandRegistry; install the engine commands "
            "(install_engine_commands) or call register_command before running commands");
    }
    return registry->execute(world, *std::move(parsed));
}

}  // namespace retreat::engine_api
