// The determinism contract of command scripts: the N-th line runs on fixed tick N (the Rust build's first scripted
// update runs no tick), pending work costs no tick, and the wall-clock timeout counts gaps between frames at most
// 1 s each. The tick numbers are derived from the documented Rust contract ("the first update starts the clock and
// runs none"); migration/reference/ holds no per-line tick numbers (its logs print none).
#include <gtest/gtest.h>

#include "retreat_engine_core/script_driver.hpp"
#include "script_fixture.hpp"

namespace retreat::engine_core {
namespace {

using testing::Recorded;
using testing::ScriptedApp;

TEST(ScriptTiming, the_nth_line_runs_on_tick_n_and_a_wait_costs_its_ticks) {
    auto script = CommandScript::read_file(std::string(RETREAT_TEST_SCRIPTS_DIR) + "/ticks.cmds");
    ASSERT_TRUE(script.has_value()) << script.error().message;
    engine_api::App app;
    install_engine_commands(app, 0);
    app.world().resource<EngineLog>().echo_to_stderr = false;
    app.world().insert_resource(Recorded{});
    app.world().insert_resource(testing::TestCounter{});
    engine_api::register_command(app, "test.record", "test.record", &testing::record_command);
    engine_api::register_command(app, "test.counter_add", "test.counter_add", &testing::counter_add_command);
    engine_api::register_command(app, "test.counter_at_least", "test.counter_at_least <n>",
                                 &testing::counter_at_least_command);
    install_command_script(app, *std::move(script));

    const auto summary = run_script_headless(app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Passed) << summary->failure;
    // Update 1 starts the clock (no tick). Tick 1 runs file line 2, tick 2 line 4, tick 3 `wait 3` (ticks 4-6 idle),
    // tick 7 line 6, tick 8 line 7, tick 9 `wait_until` (holds at once), tick 10 line 9, tick 11 `quit`.
    EXPECT_EQ(app.world().resource<Recorded>().ticks, (std::vector<std::uint64_t>{1, 2, 7, 10}));
    EXPECT_EQ(summary->ticks, 11U);
    EXPECT_EQ(summary->updates, 12U);
}

TEST(ScriptTiming, the_first_update_runs_no_tick_in_script_mode_only) {
    ScriptedApp scripted("test.record\n");
    engine_core::AppRunner runner(scripted.app);
    runner.set_mode(TimeMode::OneTickPerUpdate);
    runner.set_first_update_runs_no_tick(true);
    ASSERT_TRUE(runner.start());
    runner.update(0);
    EXPECT_EQ(scripted.app.world().resource<engine_api::FixedTime>().tick(), 0U);
    EXPECT_EQ(scripted.app.world().resource<engine_api::VirtualTime>().elapsed_ns(), 0);
    runner.update(0);
    EXPECT_EQ(scripted.app.world().resource<engine_api::FixedTime>().tick(), 1U);
    EXPECT_EQ(scripted.app.world().resource<Recorded>().ticks, (std::vector<std::uint64_t>{1}));
}

TEST(ScriptTiming, pending_work_costs_no_tick_while_frames_keep_running) {
    ScriptedApp scripted("test.record\ntest.hold 5\ntest.record\n");
    const auto summary = run_script_headless(scripted.app, 100);
    if (!summary.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(summary->outcome, ScriptProgress::Kind::Passed) << summary->failure;
    // Line 2 started the hold on tick 2; the next line runs on tick 3 although several updates passed meanwhile.
    EXPECT_EQ(scripted.app.world().resource<Recorded>().ticks, (std::vector<std::uint64_t>{1, 3}));
    EXPECT_EQ(summary->ticks, 3U);
    EXPECT_GT(summary->updates, 6U) << "the frames kept running while time was held";
}

TEST(ScriptTiming, a_failure_of_pending_work_is_reported_against_the_line_that_started_it) {
    ScriptedApp scripted("test.record\ntest.hold 100\ntest.record\n");
    engine_api::World& world = scripted.app.world();
    AppRunner runner(scripted.app);
    runner.set_mode(TimeMode::OneTickPerUpdate);
    runner.set_first_update_runs_no_tick(true);
    ASSERT_TRUE(runner.start());
    for (int update = 0; update < 4; ++update) {
        runner.update(0);
    }
    world.resource<PendingCommandWork>().fail("disk full");
    runner.update(0);
    runner.update(0);
    EXPECT_EQ(world.resource<CommandScript>().failure(), std::optional<std::string>("t.cmds:2: disk full"));
}

// Drives a script that holds forever with the given wall-clock gaps between frames.
std::optional<std::string> failure_after_frames(engine_api::DurationNs timeout_ns,
                                                const std::vector<std::int64_t>& gaps_ns,
                                                bool note_progress_each_frame = false) {
    ScriptedApp scripted("test.hold 1000000\n");
    engine_api::World& world = scripted.app.world();
    world.resource<CommandScript>().set_pending_work_timeout_ns(timeout_ns);
    AppRunner runner(scripted.app);
    runner.set_mode(TimeMode::OneTickPerUpdate);
    runner.set_first_update_runs_no_tick(true);
    EXPECT_TRUE(runner.start());
    runner.update(0);  // clock start
    runner.update(0);  // tick 1 runs the hold line
    for (const std::int64_t gap : gaps_ns) {
        if (note_progress_each_frame) {
            world.resource<PendingCommandWork>().note_progress();
        }
        runner.update(gap);
        if (world.resource<CommandScript>().failure()) {
            break;
        }
    }
    if (world.resource<CommandScript>().failure()) {
        // A failed script leaves nothing in flight and time running, so a page's later commands still work.
        EXPECT_FALSE(world.resource<PendingCommandWork>().is_busy());
        EXPECT_FALSE(world.resource<engine_api::VirtualTime>().paused());
    }
    return world.resource<CommandScript>().failure();
}

TEST(ScriptTiming, pending_work_that_makes_no_progress_fails_the_script_after_the_timeout) {
    // 30 ms frames, 100 ms timeout: the first busy frame counts no gap, so the fifth gap (150 ms) is the first to
    // pass it... counted 30, 60, 90, 120 > 100 on the fourth gap.
    const auto failure = failure_after_frames(100'000'000, std::vector<std::int64_t>(10, 30'000'000));
    if (!failure.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_TRUE(
        failure->starts_with("t.cmds:1: the work this line started did not finish within 100ms without progress "
                             "(gaps between frames counted as at most 1s); "))
        << *failure;
    EXPECT_NE(failure->find("frames ran meanwhile, the longest gap between two 0.0 s"), std::string::npos) << *failure;
    EXPECT_NE(failure->find("for `snapshot`: is a camera rendering"), std::string::npos) << *failure;
}

TEST(ScriptTiming, one_long_frame_counts_as_at_most_one_second) {
    // A 10 s frame is the process working: it counts 1 s, so a 1.5 s timeout needs a second long frame.
    EXPECT_FALSE(failure_after_frames(1'500'000'000, {10'000'000'000, 10'000'000}).has_value());
    EXPECT_TRUE(failure_after_frames(1'500'000'000, {10'000'000'000, 10'000'000'000, 10'000'000'000}).has_value());
}

TEST(ScriptTiming, progress_restarts_the_timeout) {
    EXPECT_FALSE(failure_after_frames(100'000'000, std::vector<std::int64_t>(50, 30'000'000), true).has_value());
}

TEST(ScriptTiming, the_default_timeout_is_thirty_seconds_and_the_frame_gap_cap_one_second) {
    EXPECT_EQ(pending_work_timeout_ns, 30'000'000'000);
    EXPECT_EQ(max_counted_frame_gap_ns, 1'000'000'000);
    EXPECT_EQ(wait_until_report_ticks, 1920U);
}

TEST(ScriptTiming, wait_frames_counts_frames_the_longest_gap_and_caps_each_gap) {
    WaitFrames frames;
    frames.frame(777);  // the first frame's delta is not a gap inside the wait
    frames.frame(100'000'000);
    frames.frame(2'500'000'000);
    EXPECT_EQ(frames.longest_gap_ns(), 2'500'000'000);
    EXPECT_EQ(frames.counted_ns(), 1'100'000'000);
    EXPECT_EQ(frames.describe(), "3 frames ran meanwhile, the longest gap between two 2.5 s");
    // Rust prints the f32 of the gap: 0.150000006 rounds up to 0.2, where a double (0.15) would print 0.1.
    WaitFrames short_gap;
    short_gap.frame(1);
    short_gap.frame(150'000'000);
    EXPECT_EQ(short_gap.describe(), "2 frames ran meanwhile, the longest gap between two 0.2 s");
}

}  // namespace
}  // namespace retreat::engine_core
