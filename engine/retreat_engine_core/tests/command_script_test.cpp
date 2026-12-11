// Ports of the command_script.rs tests, plus the runner's behavior from the engine CLAUDE.md "Command scripts".
#include <gtest/gtest.h>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/command_dispatch.hpp"
#include "retreat_engine_core/script_driver.hpp"
#include "script_fixture.hpp"

namespace retreat::engine_core {
namespace {

using testing::ScriptedApp;

TEST(CommandScript, skips_blank_and_comment_lines_and_keeps_line_numbers) {
    CommandScript script = CommandScript::from_text("t.cmds", "# header\n\nwait 1\n  # note\nquit\n");
    const auto first = script.take_next_command_line();
    if (!first.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(first->number, 3U);
    EXPECT_EQ(first->text, "wait 1");
    const auto second = script.take_next_command_line();
    if (!second.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(second->number, 5U);
    EXPECT_FALSE(script.take_next_command_line().has_value());
}

TEST(CommandScript, windows_line_endings_are_stripped) {
    CommandScript script = CommandScript::from_text("t.cmds", "wait 1\r\nquit\r\n");
    for (const char* expected : {"wait 1", "quit"}) {
        const auto next = script.take_next_command_line();
        if (!next.has_value()) {
            FAIL() << "missing line " << expected;
        }
        EXPECT_EQ(next->text, expected);
    }
}

TEST(CommandScript, read_file_names_the_missing_file) {
    const auto error = CommandScript::read_file("does/not/exist.cmds");
    ASSERT_FALSE(error.has_value());
    EXPECT_NE(error.error().message.find("cannot read command script `does/not/exist.cmds`"), std::string::npos)
        << error.error().message;
}

TEST(CommandScript, fail_running_script_reports_against_the_last_line_once) {
    ScriptedApp scripted("wait 1\nquit\n");
    engine_api::World& world = scripted.app.world();
    world.resource<CommandScript>().set_last_line_number(1);
    fail_running_script(world, "shader broke");
    fail_running_script(world, "second error is ignored");
    EXPECT_EQ(world.resource<CommandScript>().failure(), std::optional<std::string>("t.cmds:1: shader broke"));
}

TEST(CommandScript, fail_running_script_without_a_script_does_nothing) {
    engine_api::App app;
    fail_running_script(app.world(), "shader broke");
    EXPECT_FALSE(app.world().has_resource<CommandScript>());
}

TEST(CommandScript, a_failing_line_stops_the_script_logs_file_line_message_and_exits_with_code_1) {
    ScriptedApp scripted("test.record\ntest.counter_at_least 5\ntest.record\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Failed);
    EXPECT_EQ(summary->failure, "t.cmds:2: `test.counter_at_least` failed: counter at 0, wanted 5");
    EXPECT_EQ(scripted.app.world().resource<testing::Recorded>().ticks.size(), 1U) << "the line after it never runs";
    if constexpr (script_end_exits_app) {
        EXPECT_TRUE(summary->exit_requested);
        EXPECT_EQ(summary->exit_code, 1);
    }
    const auto& lines = scripted.app.world().resource<EngineLog>().lines;
    ASSERT_FALSE(lines.empty());
    EXPECT_EQ(lines.back(), "ERROR t.cmds:2: `test.counter_at_least` failed: counter at 0, wanted 5");
}

TEST(CommandScript, an_unknown_command_fails_with_the_known_commands_listed) {
    ScriptedApp scripted("nope.cmd\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Failed);
    EXPECT_NE(summary->failure.find("t.cmds:1: unknown command `nope.cmd`; known commands: assert.entity_exists, "),
              std::string::npos)
        << summary->failure;
}

TEST(CommandScript, a_stale_quit_ends_the_script_at_the_next_line_that_does_not_wait_as_in_rust) {
    ScriptedApp scripted("wait 2\ntest.record\ntest.record\n");
    scripted.app.world().resource<QuitRequested>().pending = true;
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    // `wait 2` does not look at the quit; the next ordinary line is the one after which the script ends.
    EXPECT_EQ(scripted.app.world().resource<testing::Recorded>().ticks.size(), 1U);
}

TEST(CommandScript, the_script_set_exists_in_every_app_so_other_modules_can_order_against_it) {
    engine_api::App app;
    install_engine_commands(app, 0);
    app.add_system(
        engine_api::Schedule::FixedUpdate,
        engine_api::system_desc("test.after_script", &testing::hold_system, {std::string(command_script_set)}));
    EXPECT_TRUE(app.finish().has_value());
}

TEST(CommandScript, a_script_that_runs_to_its_end_passes_and_a_quit_exits_with_success) {
    ScriptedApp scripted("test.record\nquit\ntest.record\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Passed);
    EXPECT_EQ(scripted.app.world().resource<testing::Recorded>().ticks.size(), 1U) << "nothing runs after quit";
    EXPECT_EQ(summary->exit_requested, script_end_exits_app);
    EXPECT_EQ(summary->exit_code, 0);
}

TEST(CommandScript, an_empty_script_passes_at_once) {
    ScriptedApp scripted("# nothing\n\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Passed);
}

TEST(CommandScript, a_script_that_never_ends_is_reported_after_the_update_limit) {
    ScriptedApp scripted("wait 1000000\n");
    const auto summary = run_script_headless(scripted.app, 50);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Failed);
    EXPECT_EQ(summary->failure, "the script did not finish within 50 updates");
}

TEST(CommandScript, a_repeat_until_line_stops_when_its_condition_holds) {
    ScriptedApp scripted("repeat_until 5 3 test.counter_at_least 2 do test.counter_add\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(scripted.app.world().resource<testing::TestCounter>().value, 2U) << "two runs reached the goal, no third";
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Passed);
}

TEST(CommandScript, a_repeat_until_line_that_never_succeeds_fails_with_a_clear_message) {
    ScriptedApp scripted("repeat_until 2 3 test.counter_at_least 9 do test.counter_add\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(scripted.app.world().resource<testing::TestCounter>().value, 2U);
    EXPECT_TRUE(summary->failure.starts_with(
        "t.cmds:1: still failing after running `test.counter_add` 2 times, 3 ticks apart: "))
        << summary->failure;
    EXPECT_NE(summary->failure.find("counter at 2, wanted 9"), std::string::npos) << summary->failure;
}

TEST(CommandScript, a_malformed_repeat_until_or_wait_until_line_says_how_to_fix_it) {
    ScriptedApp repeat("repeat_until 3 4 test.counter_at_least 1\n");
    const auto first = run_script_headless(repeat.app, 10);
    if (!first.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_NE(first->failure.find("t.cmds:1: `repeat_until` needs ` do `"), std::string::npos) << first->failure;
    ScriptedApp wait("wait_until soon quit\n");
    const auto second = run_script_headless(wait.app, 10);
    if (!second.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(second->failure,
              "t.cmds:1: `wait_until` tick limit `soon` is not a whole number; usage: wait_until <max_ticks> <command "
              "line...>");
    ScriptedApp lonely("wait_until\n");
    const auto third = run_script_headless(lonely.app, 10);
    if (!third.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_NE(third->failure.find("`wait_until` needs a tick limit and a command line"), std::string::npos);
}

TEST(CommandScript, wait_until_retries_every_tick_and_fails_with_the_commands_own_last_error) {
    ScriptedApp scripted("wait_until 3 test.counter_at_least 1\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->failure,
              "t.cmds:1: still failing after waiting 3 ticks: `test.counter_at_least` failed: counter at 0, wanted 1");
    // The line ran on ticks 1 to 4: the first try and three retries.
    EXPECT_EQ(summary->ticks, 4U);
}

TEST(CommandScript, wait_until_goes_on_as_soon_as_the_condition_holds) {
    ScriptedApp scripted("wait_until 100 test.tick_at_least 5\ntest.record\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Passed);
    EXPECT_EQ(scripted.app.world().resource<testing::Recorded>().ticks, (std::vector<std::uint64_t>{6}));
}

TEST(CommandScript, a_replayed_tick_never_runs_a_script_line_but_a_catch_up_tick_does) {
    ScriptedApp scripted("test.record\ntest.record\n");
    ASSERT_TRUE(scripted.app.finish());
    scripted.app.run_fixed_tick(engine_api::TickKind::Replay);
    EXPECT_TRUE(scripted.app.world().resource<testing::Recorded>().ticks.empty());
    scripted.app.run_fixed_tick(engine_api::TickKind::CatchUp);
    EXPECT_EQ(scripted.app.world().resource<testing::Recorded>().ticks.size(), 1U);
}

TEST(CommandScript, dispatch_reports_a_failing_button_and_fails_the_running_script) {
    ScriptedApp scripted("wait 5\n");
    engine_api::World& world = scripted.app.world();
    dispatch_command_line(world, "toolbar button \"drop_box\"", "test.counter_at_least 3");
    EXPECT_EQ(world.resource<CommandScript>().failure(),
              std::optional<std::string>(
                  "t.cmds:0: toolbar button \"drop_box\": `test.counter_at_least` failed: counter at 0, wanted 3"));
    dispatch_command_line(world, "key", "test.counter_add");  // a good line does nothing to the log
    EXPECT_EQ(world.resource<testing::TestCounter>().value, 1U);
}

TEST(CommandScript, dispatch_without_a_script_only_logs) {
    engine_api::App app;
    install_engine_commands(app, 0);
    app.world().resource<EngineLog>().echo_to_stderr = false;
    dispatch_command_line(app.world(), "key F1", "nope");
    ASSERT_EQ(app.world().resource<EngineLog>().lines.size(), 1U);
    EXPECT_TRUE(app.world().resource<EngineLog>().lines[0].starts_with("ERROR key F1: unknown command `nope`"));
}

}  // namespace
}  // namespace retreat::engine_core
