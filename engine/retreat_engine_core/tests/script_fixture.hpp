// A tiny app for script tests: the engine commands, a few test commands that record what they saw, and a script.
// The commands only read and write resources, so they are valid commands (plain functions, no hidden state).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/app_exit.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/builtin_commands.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_core/platform_traits.hpp"

namespace retreat::engine_core::testing {

// What `test.record` saw: the fixed tick it ran on, and the update (frame) number.
struct Recorded {
    std::vector<std::uint64_t> ticks;
};

// `test.hold` work: finished by the Update system after this many more updates.
struct HoldState {
    std::uint32_t updates_left = 0;
    bool active = false;
};

struct TestCounter {
    std::uint32_t value = 0;
};

inline engine_api::CommandResult record_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    world.resource<Recorded>().ticks.push_back(world.resource<engine_api::FixedTime>().tick());
    return engine_api::CommandOutcome::proceed();
}

// `test.hold <updates>`: starts pending work that finishes after that many updates.
inline engine_api::CommandResult hold_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto updates = args.parse<std::uint32_t>(0, "updates");
    if (!updates) {
        return std::unexpected(updates.error());
    }
    world.resource<PendingCommandWork>().start();
    world.resource<HoldState>() = HoldState{.updates_left = *updates, .active = true};
    return engine_api::CommandOutcome::proceed();
}

inline void hold_system(engine_api::World& world) {
    auto& hold = world.resource<HoldState>();
    if (!hold.active) {
        return;
    }
    if (hold.updates_left > 0) {
        --hold.updates_left;
    }
    if (hold.updates_left == 0) {
        hold.active = false;
        world.resource<PendingCommandWork>().finish();
    }
}

inline engine_api::CommandResult counter_add_command(engine_api::World& world, const engine_api::CommandArgs&) {
    ++world.resource<TestCounter>().value;
    return engine_api::CommandOutcome::proceed();
}

// `test.counter_at_least <n>`: holds once the counter reached n.
inline engine_api::CommandResult counter_at_least_command(engine_api::World& world,
                                                          const engine_api::CommandArgs& args) {
    const auto wanted = args.parse<std::uint32_t>(0, "n");
    if (!wanted) {
        return std::unexpected(wanted.error());
    }
    const std::uint32_t value = world.resource<TestCounter>().value;
    if (value >= *wanted) {
        return engine_api::CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("counter at " + std::to_string(value) + ", wanted " + std::to_string(*wanted)));
}

// `test.tick_at_least <n>`: holds once the fixed tick reached n.
inline engine_api::CommandResult tick_at_least_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto wanted = args.parse<std::uint64_t>(0, "n");
    if (!wanted) {
        return std::unexpected(wanted.error());
    }
    const std::uint64_t tick = world.resource<engine_api::FixedTime>().tick();
    if (tick >= *wanted) {
        return engine_api::CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("tick " + std::to_string(tick) + ", wanted " + std::to_string(*wanted)));
}

// An app with the engine commands and the test commands, and a script. Not started: tests start it or run it.
class ScriptedApp {
public:
    explicit ScriptedApp(std::string_view script_text, std::uint64_t seed = 0) {
        engine_api::World& world = app.world();
        install_engine_commands(app, seed);
        world.resource<EngineLog>().echo_to_stderr = false;
        world.insert_resource(Recorded{});
        world.insert_resource(HoldState{});
        world.insert_resource(TestCounter{});
        engine_api::register_command(app, "test.record", "test.record", &record_command);
        engine_api::register_command(app, "test.hold", "test.hold <updates>", &hold_command);
        engine_api::register_command(app, "test.counter_add", "test.counter_add", &counter_add_command);
        engine_api::register_command(app, "test.counter_at_least", "test.counter_at_least <n>",
                                     &counter_at_least_command);
        engine_api::register_command(app, "test.tick_at_least", "test.tick_at_least <n>", &tick_at_least_command);
        app.add_system(engine_api::Schedule::Update, engine_api::system_desc("test.hold_system", &hold_system));
        install_command_script(app, CommandScript::from_text("t.cmds", script_text));
    }

    engine_api::App app;
};

}  // namespace retreat::engine_core::testing
