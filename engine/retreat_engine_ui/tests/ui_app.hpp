// A test app: the engine's commands, input, the UI and a script, with one panel and one widget (the panel of the Rust
// tests/engine/ui_commands.rs).
#pragma once

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/script_driver.hpp"
#include "retreat_engine_input/input.hpp"
#include "retreat_engine_ui/ui.hpp"

namespace retreat::engine_ui::testing {

inline engine_api::CommandResult noop(engine_api::World& /*world*/, const engine_api::CommandArgs& /*args*/) {
    return engine_api::CommandOutcome::proceed();
}

struct Presses {
    std::uint32_t count = 0;
};

inline engine_api::CommandResult count_press(engine_api::World& world, const engine_api::CommandArgs& /*args*/) {
    ++world.resource<Presses>().count;
    return engine_api::CommandOutcome::proceed();
}

inline engine_api::CommandResult assert_presses(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto expected = args.parse<std::uint32_t>(0, "n");
    if (!expected || world.resource<const Presses>().count != *expected) {
        return std::unexpected(args.failure("pressed " + std::to_string(world.resource<const Presses>().count)));
    }
    return engine_api::CommandOutcome::proceed();
}

inline void install_test_ui(engine_api::App& app, const std::string& script, UiSetup setup) {
    engine_core::install_engine_commands(app, 0);
    engine_input::install_input(app);
    install_ui(app, std::move(setup));
    engine_core::install_command_script(app, engine_core::CommandScript::from_text("test.cmds", script));
    app.world().resource<engine_core::EngineLog>().echo_to_stderr = false;
    engine_api::register_command(app, "test.noop", "test.noop", &noop);
    app.insert_resource(Presses{});
    engine_api::register_command(app, "test.count", "test.count", &count_press);
    engine_api::register_command(app, "assert.test_presses", "assert.test_presses <n>", &assert_presses);
    engine_api::register_panel(app, {.id = "menu",
                                     .title = "Menu",
                                     .anchor = engine_api::PanelAnchor::Center,
                                     .direction = engine_api::PanelDirection::Column,
                                     .entries = {{.id = "one", .label = "One", .command_line = "test.count"},
                                                 {.id = "two", .label = "Two", .command_line = "test.noop"}},
                                     .visible = false});
    engine_api::register_hud_widget(app, {.id = "status",
                                          .anchor = engine_api::HudAnchor::TopLeft,
                                          .kind = engine_api::HudKind::text(20.0F),
                                          .visible = true});
}

// Runs the script to its end; the failure (`file:line: message`), empty when it passed.
inline std::string run(engine_api::App& app) {
    const auto summary = engine_core::run_script_headless(app, 2000);
    EXPECT_TRUE(summary.has_value());
    return summary ? summary->failure : std::string("the app did not start");
}

}  // namespace retreat::engine_ui::testing
