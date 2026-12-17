// Input in an app without a window: scripted presses run the bound action once, held state follows the keys per tick,
// events behave like a device, and mistakes give clear errors. Ports
// crates/retreat_engine/tests/engine/input_actions_commands.rs (the art-loading hold is InputGate::hold_all, the UI
// hover is InputGate::pointer_over_ui).
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/command_dispatch.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/script_driver.hpp"
#include "retreat_engine_input/input.hpp"

namespace retreat::engine_input {
namespace {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::InputKey;
using engine_api::Schedule;
using engine_api::World;

struct Seen {
    std::uint32_t hits = 0;
    std::uint32_t others = 0;
    std::vector<bool> held_log;
};

// What a UI would write every frame.
struct TestUi {
    bool typing = false;
    bool pointer_over_ui = false;
    bool hold_all = false;
};

CommandResult hit_command(World& world, const CommandArgs& /*args*/) {
    ++world.resource<Seen>().hits;
    return CommandOutcome::proceed();
}

CommandResult other_command(World& world, const CommandArgs& /*args*/) {
    ++world.resource<Seen>().others;
    return CommandOutcome::proceed();
}

CommandResult capture_command(World& world, const CommandArgs& /*args*/) {
    world.resource<engine_api::KeyCapture>().start("hit");
    return CommandOutcome::proceed();
}

CommandResult lose_focus_command(World& world, const CommandArgs& /*args*/) {
    world.resource<PendingInputEvents>().events.emplace_back(FocusLostEvent{});
    return CommandOutcome::proceed();
}

// Device motion, which scripted pointer moves do not have.
CommandResult move_mouse_command(World& world, const CommandArgs& /*args*/) {
    world.resource<PendingInputEvents>().events.emplace_back(
        PointerMoveEvent{.x = 0.0F, .y = 0.0F, .dx = 5.0F, .dy = 3.0F});
    return CommandOutcome::proceed();
}

void write_gate(World& world) {
    const auto& ui = world.resource<const TestUi>();
    world.resource<InputGate>() =
        InputGate{.typing = ui.typing, .pointer_over_ui = ui.pointer_over_ui, .hold_all = ui.hold_all};
}

void record_held(World& world) {
    world.resource<Seen>().held_log.push_back(world.resource<const engine_api::InputActions>().is_held("hit"));
}

class InputApp {
public:
    InputApp() {
        engine_core::install_engine_commands(app, 0);
        app.world().resource<engine_core::EngineLog>().echo_to_stderr = false;
        install_input(app);
        app.world().insert_resource(Seen{});
        app.world().insert_resource(TestUi{});
        engine_api::register_command(app, "test.hit", "test.hit", &hit_command);
        engine_api::register_command(app, "test.other", "test.other", &other_command);
        engine_api::register_command(app, "test.capture", "test.capture", &capture_command);
        engine_api::register_command(app, "test.lose_focus", "test.lose_focus", &lose_focus_command);
        engine_api::register_command(app, "test.move_mouse", "test.move_mouse", &move_mouse_command);
        engine_api::register_action(app, {.id = "hit", .command_line = "test.hit", .default_keys = {InputKey::Space}});
        engine_api::register_action(app,
                                    {.id = "other", .command_line = "test.other", .default_keys = {InputKey::Space}});
        app.add_system(Schedule::PreUpdate, engine_api::system_desc("test.write_gate", &write_gate, {}, {},
                                                                    {std::string(input_ui_gate_set)}));
        app.add_system(Schedule::FixedUpdate, engine_api::system_desc("test.record_held", &record_held,
                                                                      {std::string(engine_api::input_actions_set)}));
    }

    void has_window() {
        app.world().resource<PointerFacts>().has_window = true;
    }
    TestUi& ui() {
        return app.world().resource<TestUi>();
    }
    const Seen& seen() {
        return app.world().resource<Seen>();
    }

    // Runs the script to its end; returns its failure (empty when it passed).
    std::string run(std::string_view script) {
        engine_core::install_command_script(app, engine_core::CommandScript::from_text("test.cmds", script));
        const auto summary = engine_core::run_script_headless(app, 200);
        if (!summary) {
            ADD_FAILURE() << "the app did not start";
            return "not started";
        }
        return summary->failure;
    }

    engine_api::App app;
};

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

TEST(InputScript, key_down_runs_the_bound_command_once_however_long_it_is_held) {
    InputApp input;
    EXPECT_EQ(input.run("input.key_down Space\nwait 10\nassert.input_held hit\nquit\n"), "");
    EXPECT_EQ(input.seen().hits, 1U);
}

TEST(InputScript, pressing_again_after_a_release_runs_the_command_again) {
    InputApp input;
    EXPECT_EQ(
        input.run("input.key_down Space\nwait 2\ninput.key_up Space\nwait 2\ninput.key_down Space\nwait 2\nquit\n"),
        "");
    EXPECT_EQ(input.seen().hits, 2U);
}

TEST(InputScript, held_state_is_seen_by_module_systems_in_the_same_tick) {
    InputApp input;
    EXPECT_EQ(input.run("assert.input_not_held hit\ninput.key_down Space\nassert.input_held hit\ninput.key_up Space\n"
                        "wait 1\nassert.input_not_held hit\nquit\n"),
              "");
    const auto& log = input.seen().held_log;
    ASSERT_GE(log.size(), 4U);
    EXPECT_EQ(std::vector<bool>(log.begin(), log.begin() + 4), (std::vector<bool>{false, true, true, false}));
}

TEST(InputScript, tap_holds_the_key_for_exactly_one_tick_and_runs_the_command_once) {
    InputApp held;
    EXPECT_EQ(held.run("input.tap Space\nassert.input_held hit\nquit\n"), "");
    EXPECT_EQ(held.seen().hits, 1U);
    InputApp released;
    EXPECT_EQ(released.run("input.tap Space\nwait 1\nassert.input_not_held hit\nquit\n"), "");
    EXPECT_EQ(released.seen().hits, 1U);
}

// DC4 (from A2): a real press and release that reach the same frame. The bound command still runs once (it fires on
// the press), but the key is already up when the tick reads held state, so a held action (an attack) sees nothing.
// The Rust engine does the same (`update_held_actions` reads `pressed`, never `just_pressed`, input_actions.rs), so
// this is parity, not a defect: latching the press for one tick would be a design change.
TEST(InputDevice, a_press_and_release_in_one_frame_runs_the_command_but_is_never_held) {
    InputApp input;
    engine_core::AppRunner runner(input.app);
    ASSERT_TRUE(runner.start().has_value());
    const auto tick = input.app.world().resource<engine_api::FixedTime>().timestep_ns();
    auto& events = input.app.world().resource<PendingInputEvents>().events;
    events.emplace_back(key_event(InputKey::Space, true));
    events.emplace_back(key_event(InputKey::Space, false));
    runner.update(tick * 3);
    EXPECT_EQ(input.seen().hits, 1U) << "the command runs on the press";
    EXPECT_EQ(input.seen().held_log, (std::vector<bool>{false, false, false})) << "no tick saw the key down";
}

// A slow frame runs many ticks: a tap must not be held in all of them (one click fired two or three shots).
TEST(InputRealTime, a_tap_is_held_for_one_tick_of_a_slow_frame) {
    InputApp input;
    engine_core::AppRunner runner(input.app);
    ASSERT_TRUE(runner.start().has_value());
    const auto tick = input.app.world().resource<engine_api::FixedTime>().timestep_ns();
    engine_core::dispatch_command_line(input.app.world(), "test", "input.tap Space");
    // A frame that runs no tick keeps the key for the next one.
    runner.update(0);
    // Tapped again before a tick saw it: still one press, not an error.
    engine_core::dispatch_command_line(input.app.world(), "test", "input.tap Space");
    runner.update(tick * 5);
    EXPECT_EQ(input.seen().held_log, (std::vector<bool>{true, false, false, false, false}));
    EXPECT_EQ(input.seen().hits, 1U);
}

TEST(InputScript, two_actions_on_one_key_both_run) {
    InputApp input;
    EXPECT_EQ(input.run("input.tap Space\nwait 1\nquit\n"), "");
    EXPECT_EQ(input.seen().hits, 1U);
    EXPECT_EQ(input.seen().others, 1U);
}

TEST(InputScript, bind_and_unbind_change_which_key_runs_the_action) {
    InputApp input;
    EXPECT_EQ(input.run("input.unbind hit Space\ninput.bind hit Q\ninput.tap Space\nwait 1\ninput.tap Q\nwait 1\n"
                        "input.list\nquit\n"),
              "");
    EXPECT_EQ(input.seen().hits, 1U);
    EXPECT_EQ(input.seen().others, 1U);
}

TEST(InputScript, mouse_buttons_work_like_keys) {
    InputApp input;
    EXPECT_EQ(input.run("input.bind hit MouseLeft\ninput.tap MouseLeft\nwait 1\nquit\n"), "");
    EXPECT_EQ(input.seen().hits, 1U);
}

TEST(InputScript, a_mouse_press_over_a_ui_element_runs_no_action_but_a_key_does) {
    InputApp input;
    input.ui().pointer_over_ui = true;
    EXPECT_EQ(input.run("input.bind hit MouseLeft\ninput.tap MouseLeft\nwait 1\ninput.tap Space\nwait 1\nquit\n"), "");
    EXPECT_EQ(input.seen().hits, 1U);
}

TEST(InputScript, a_mouse_button_pressed_over_ui_is_not_held_but_is_held_elsewhere) {
    const std::string_view script = "input.bind hit MouseLeft\ninput.key_down MouseLeft\nwait 2\n";
    InputApp over_ui;
    over_ui.ui().pointer_over_ui = true;
    EXPECT_EQ(over_ui.run(std::string(script) + "assert.input_not_held hit\nquit\n"), "");
    InputApp elsewhere;
    EXPECT_EQ(elsewhere.run(std::string(script) + "assert.input_held hit\nquit\n"), "");
}

TEST(InputScript, a_focused_text_field_or_a_hold_stops_every_action) {
    for (const bool typing : {true, false}) {
        InputApp input;
        input.ui().typing = typing;
        input.ui().hold_all = !typing;
        EXPECT_EQ(input.run("input.key_down Space\nwait 3\nassert.input_not_held hit\nquit\n"), "");
        EXPECT_EQ(input.seen().hits, 0U);
    }
}

TEST(InputScript, a_captured_key_is_the_new_binding_and_runs_nothing) {
    InputApp input;
    EXPECT_EQ(input.run("test.capture\nassert.input_not_held hit\ninput.tap Space\nwait 1\nquit\n"), "");
    EXPECT_EQ(input.seen().hits, 0U);
    EXPECT_EQ(input.app.world().resource<engine_api::KeyCapture>().take_result(),
              std::make_pair(std::string("hit"), InputKey::Space));
}

TEST(InputScript, errors_name_the_command_the_bad_value_and_the_valid_choices) {
    const auto failure_of = [](std::string_view script) { return InputApp{}.run(script); };
    const std::string key = failure_of("input.key_down Spcae\nquit\n");
    EXPECT_TRUE(contains(key, "unknown key `Spcae`")) << key;
    EXPECT_TRUE(contains(key, "keys: A, B")) << key;
    const std::string action = failure_of("input.bind jmup Space\nquit\n");
    EXPECT_TRUE(contains(action, "no action `jmup`; actions: hit, other")) << action;
    const std::string unbound = failure_of("input.unbind hit Q\nquit\n");
    EXPECT_TRUE(contains(unbound, "not bound to `Q`")) << unbound;
    const std::string down = failure_of("input.key_down Space\ninput.tap Space\nquit\n");
    EXPECT_TRUE(contains(down, "already down")) << down;
    const std::string held = failure_of("assert.input_held hit\nquit\n");
    EXPECT_TRUE(contains(held, "action `hit` is not held")) << held;
}

TEST(InputStartup, an_action_with_an_unregistered_command_is_fatal_at_start) {
    InputApp input;
    engine_api::register_action(input.app,
                                {.id = "broken", .command_line = "no.such_command", .default_keys = {InputKey::X}});
    engine_core::AppRunner runner(input.app);
    try {
        const auto started = runner.start();
        FAIL() << "started, " << started.has_value();
    } catch (const engine_api::FatalError& error) {
        EXPECT_TRUE(contains(error.what(), "input action `broken` runs command `no.such_command`")) << error.what();
    }
}

TEST(InputStartup, an_axis_over_an_unregistered_action_is_fatal_at_start) {
    InputApp input;
    engine_api::register_axis(input.app, {.id = "walk_x", .negative_action = "nowhere", .positive_action = "hit"});
    engine_core::AppRunner runner(input.app);
    EXPECT_THROW({ EXPECT_TRUE(runner.start().has_value()); }, engine_api::FatalError);
}

TEST(InputStartup, an_action_may_name_a_command_registered_later) {
    InputApp input;
    engine_api::register_action(input.app,
                                {.id = "early", .command_line = "late.command", .default_keys = {InputKey::X}});
    engine_api::register_command(input.app, "late.command", "late.command", &hit_command);
    engine_core::AppRunner runner(input.app);
    EXPECT_TRUE(runner.start().has_value());
}

TEST(InputDevice, scripted_pointer_events_reach_actions_on_the_next_frame) {
    InputApp input;
    input.has_window();
    EXPECT_EQ(input.run("input.bind hit MouseLeft\ninput.pointer_move 10 20\ninput.pointer_press\nwait 1\n"
                        "assert.input_held hit\ninput.pointer_release\nwait 1\nassert.input_not_held hit\nquit\n"),
              "");
    EXPECT_EQ(input.seen().hits, 1U);
}

TEST(InputDevice, typed_and_pressed_keys_run_their_actions) {
    InputApp input;
    input.has_window();
    EXPECT_EQ(input.run("input.bind hit A\ninput.bind other Enter\ninput.type_keys a\nwait 1\n"
                        "input.press_key Enter\nwait 1\nquit\n"),
              "");
    EXPECT_EQ(input.seen().hits, 1U);
    EXPECT_EQ(input.seen().others, 1U);
}

TEST(InputDevice, losing_the_focus_releases_every_key) {
    InputApp input;
    EXPECT_EQ(input.run("input.key_down Space\ntest.lose_focus\nwait 1\nassert.input_not_held hit\nquit\n"), "");
}

TEST(InputDevice, pointer_commands_need_a_window_and_a_position) {
    const std::string headless = InputApp{}.run("input.pointer_move 1 1\nquit\n");
    EXPECT_TRUE(contains(headless, "there is no primary window")) << headless;
    InputApp input;
    input.has_window();
    const std::string nowhere = input.run("input.pointer_press\nquit\n");
    EXPECT_TRUE(contains(nowhere, "the pointer has not moved yet")) << nowhere;
}

TEST(AnalogScript, look_and_axes_follow_the_script_and_the_actions) {
    InputApp input;
    engine_api::register_action(input.app, {.id = "left", .command_line = "", .default_keys = {InputKey::A}});
    engine_api::register_action(input.app, {.id = "right", .command_line = "", .default_keys = {InputKey::D}});
    engine_api::register_axis(input.app, {.id = "walk_x", .negative_action = "left", .positive_action = "right"});
    EXPECT_EQ(input.run("input.look 3 -1\nassert.input_look 3 -1\nassert.input_look 0 0\ninput.key_down A\n"
                        "assert.input_axis walk_x -1\ninput.set_axis walk_x 0.5\nassert.input_axis walk_x 0.5\n"
                        "input.clear_axis walk_x\nassert.input_axis walk_x -1\nquit\n"),
              "");
    const std::string wrong = [&] {
        InputApp other;
        return other.run("assert.input_look 1 0\nquit\n");
    }();
    EXPECT_TRUE(contains(wrong, "look of the last tick is [0, 0], expected [1, 0]")) << wrong;
}

TEST(AnalogScript, mouse_movement_is_look_only_while_the_cursor_is_captured) {
    InputApp input;
    input.has_window();
    EXPECT_EQ(input.run("test.move_mouse\nassert.cursor_not_wanted\nassert.input_look 0 0\ninput.capture_cursor\n"
                        "test.move_mouse\nassert.cursor_wanted\nassert.input_look 5 3\ninput.pointer_move 10 10\n"
                        "input.pointer_move 90 90\nassert.input_look 0 0\ninput.release_cursor\n"
                        "assert.cursor_not_wanted\nquit\n"),
              "");
}

}  // namespace
}  // namespace retreat::engine_input
