#include "retreat_engine_core/builtin_commands.hpp"

#include <cstdint>
#include <string>

#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/app_exit.hpp"
#include "retreat_engine_core/platform_traits.hpp"
#include "retreat_engine_core/quit_hooks.hpp"

namespace retreat::engine_core {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::World;

namespace {

// `wait <frames>`: a script stays idle for <frames> ticks after this line.
CommandResult wait_command(World& /*world*/, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto frames = args.parse<std::uint32_t>(0, "frames");
    if (!frames) {
        return std::unexpected(frames.error());
    }
    return CommandOutcome::wait(*frames);
}

// `quit`: ends the script. On native it also exits the app successfully at the end of this frame; in the browser the
// page stays up so `__retreat.status()` can report the result. The QuitHooks run first.
CommandResult quit_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    if (const QuitHooks* quit = world.try_resource<QuitHooks>()) {
        for (const QuitHook hook : quit->hooks) {
            hook(world);
        }
    }
    if (script_end_exits_app) {
        request_exit_success(world);
    }
    // Ends the running script (the runner reads it).
    world.resource<QuitRequested>().pending = true;
    return CommandOutcome::proceed();
}

// `assert.entity_exists <name>`: fails unless exactly one entity has this Name.
CommandResult assert_entity_exists_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    if (const auto found = engine_api::find_unique_entity_by_name(world, args, *name); !found) {
        return std::unexpected(found.error());
    }
    return CommandOutcome::proceed();
}

}  // namespace

void install_builtin_commands(engine_api::App& app) {
    app.world().init_resource<QuitRequested>();
    engine_api::register_command(app, "wait", "wait <frames>", &wait_command);
    engine_api::register_command(app, "quit", "quit", &quit_command);
    engine_api::register_command(app, "assert.entity_exists", "assert.entity_exists <name>",
                                 &assert_entity_exists_command);
}

}  // namespace retreat::engine_core
