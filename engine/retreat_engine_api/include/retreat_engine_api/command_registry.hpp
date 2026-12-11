// The command registry: every command by id, and the single function that runs one line.
//
// Everything is a command: scripts, UI buttons, keys, the browser bridge and network inputs all run a line of text
// through `run_command_line` (or `dispatch_command_line` in retreat_engine_core, which also reports failures).
//
// A handler is a plain function `CommandResult handler(World&, const CommandArgs&)`, not a std::function: like a
// system, a capturing closure would hide state outside the World where snapshots and `state.hash` cannot see it;
// configuration lives in resources. A handler validates its arguments first (`args.expect_count`, `args.parse<T>`),
// so every error names the command, the bad value and the usage. Commands address entities by NAME, never by
// `Entity` handle (handles are short-lived).
#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/command_args.hpp"
#include "retreat_engine_api/command_error.hpp"
#include "retreat_engine_api/command_line.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

// What the caller does after a command succeeded: go on (a script runs its next line on the next tick) or stay
// idle for `wait_frames` ticks first (`wait`).
struct CommandOutcome {
    std::uint32_t wait_frames = 0;

    [[nodiscard]] static CommandOutcome proceed() {
        return CommandOutcome{};
    }
    [[nodiscard]] static CommandOutcome wait(std::uint32_t frames) {
        return CommandOutcome{.wait_frames = frames};
    }
    [[nodiscard]] bool operator==(const CommandOutcome&) const = default;
};

using CommandResult = std::expected<CommandOutcome, CommandError>;
using CommandHandler = CommandResult (*)(World&, const CommandArgs&);

// Every command of the app, by id, sorted (so the list in an error message is stable). One per World, a resource
// created by `register_command`.
class CommandRegistry {  // NOLINT(bugprone-exception-escape): the implicit move of std::map may allocate; never on a
                         // hot path
public:
    // Adds a command. `id` is one word (`area.verb`, e.g. `physics.spawn_box`); `usage` shows how to call it
    // (`wait <frames>`) and is printed in argument errors.
    // FatalError when `id` is empty, contains whitespace or is already registered (two features claiming one id is a
    // bug to fix in code, as in the Rust build), when `handler` is null, or while a command is running.
    void add(std::string_view id, std::string_view usage, CommandHandler handler);

    [[nodiscard]] bool contains(std::string_view id) const;
    // All registered ids, sorted.
    [[nodiscard]] std::vector<std::string> ids() const;
    // The usage text of a command; empty when unknown.
    [[nodiscard]] std::string usage_of(std::string_view id) const;

    // Runs one parsed line. Used by run_command_line.
    [[nodiscard]] CommandResult execute(World& world, ParsedCommandLine line);

private:
    struct Entry {
        std::string usage;
        CommandHandler handler = nullptr;
    };

    std::map<std::string, Entry, std::less<>> commands_;
    // True while a handler runs: a command must never run another command (the Rust registry is taken out of the
    // world meanwhile and panics), so UI that a command triggers defers to the next system.
    bool running_ = false;
};

// Registers a command, creating the CommandRegistry resource if needed (the "app.register_command" of the error text
// of an unknown command). Call it from a module's `install_<module>(App&)`; FatalError after App::finish().
void register_command(App& app, std::string_view id, std::string_view usage, CommandHandler handler);

// Runs one line of command text, e.g. `wait 3`. A blank line or a comment does nothing and returns proceed().
// FatalError when the world has no CommandRegistry or when called from inside a command handler.
[[nodiscard]] CommandResult run_command_line(World& world, std::string_view line);

}  // namespace retreat::engine_api
