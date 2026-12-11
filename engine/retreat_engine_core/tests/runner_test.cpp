// The frame loop. Rust: command_script_runner.rs `pending_work_holds_the_next_line_and_costs_no_tick`,
// `simulation_time_is_paused_while_work_is_pending`; "Even motion on screen" (overstep kept).
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_core/app_runner.hpp"

namespace {

using retreat::engine_api::App;
using retreat::engine_api::DurationNs;
using retreat::engine_api::FatalError;
using retreat::engine_api::FixedTime;
using retreat::engine_api::RealTime;
using retreat::engine_api::Schedule;
using retreat::engine_api::system_desc;
using retreat::engine_api::TickContext;
using retreat::engine_api::VirtualTime;
using retreat::engine_api::World;
using retreat::engine_core::AppRunner;
using retreat::engine_core::TimeMode;

constexpr DurationNs step = 15'625'000;

struct Trace {
    std::vector<std::string> lines;
    int fixed_ticks = 0;
    int updates = 0;
};

void note(World& world, const char* what) {
    world.resource<Trace>().lines.emplace_back(what);
}
void on_startup(World& world) {
    note(world, "startup");
}
void on_pre(World& world) {
    note(world, "pre");
}
void on_first(World& world) {
    note(world, "first");
}
void on_fixed(World& world) {
    note(world, "fixed");
    ++world.resource<Trace>().fixed_ticks;
}
void on_last_fixed(World& world) {
    note(world, "fixed_last");
}
void on_update(World& world) {
    note(world, "update");
    ++world.resource<Trace>().updates;
}
void on_post(World& world) {
    note(world, "post");
}
void on_last(World& world) {
    note(world, "last");
}

struct Fixture {
    App app;
    AppRunner runner{app};
    Fixture() {
        app.insert_resource(Trace{});
        app.add_system(Schedule::Startup, system_desc("t.startup", &on_startup));
        app.add_system(Schedule::PreUpdate, system_desc("t.pre", &on_pre));
        app.add_system(Schedule::FixedFirst, system_desc("t.first", &on_first));
        app.add_system(Schedule::FixedUpdate, system_desc("t.fixed", &on_fixed));
        app.add_system(Schedule::FixedLast, system_desc("t.fixed_last", &on_last_fixed));
        app.add_system(Schedule::Update, system_desc("t.update", &on_update));
        app.add_system(Schedule::PostUpdate, system_desc("t.post", &on_post));
        app.add_system(Schedule::Last, system_desc("t.last", &on_last));
    }
    Trace& trace() {
        return app.world().resource<Trace>();
    }
    FixedTime& fixed() {
        return app.world().resource<FixedTime>();
    }
    VirtualTime& clock() {
        return app.world().resource<VirtualTime>();
    }
};

TEST(Runner, update_before_start_is_fatal) {
    Fixture fixture;
    EXPECT_THROW(fixture.runner.update(step), FatalError);
}

TEST(Runner, start_runs_startup_once_and_a_frame_runs_every_schedule_in_order) {
    Fixture fixture;
    ASSERT_TRUE(fixture.runner.start());
    ASSERT_TRUE(fixture.runner.start());
    fixture.runner.update(step);
    EXPECT_EQ(fixture.trace().lines,
              (std::vector<std::string>{"startup", "pre", "first", "fixed", "fixed_last", "update", "post", "last"}));
}

TEST(Runner, real_time_turns_frame_time_into_ticks_and_keeps_the_overstep) {
    Fixture fixture;
    ASSERT_TRUE(fixture.runner.start());
    fixture.runner.update(20'000'000);  // one tick, 4.375 ms left over
    EXPECT_EQ(fixture.trace().fixed_ticks, 1);
    EXPECT_EQ(fixture.fixed().overstep_ns(), 20'000'000 - step);
    fixture.runner.update(10'000'000);  // 14.375 ms: no tick yet
    EXPECT_EQ(fixture.trace().fixed_ticks, 1);
    fixture.runner.update(2'000'000);  // 16.375 ms: the second tick
    EXPECT_EQ(fixture.trace().fixed_ticks, 2);
    EXPECT_EQ(fixture.fixed().overstep_ns(), 32'000'000 - 2 * step);
    EXPECT_EQ(fixture.trace().updates, 3);
}

TEST(Runner, one_second_of_frames_is_exactly_64_ticks_with_no_drift) {
    Fixture fixture;
    ASSERT_TRUE(fixture.runner.start());
    for (int frame = 0; frame < 100; ++frame) {
        fixture.runner.update(10'000'000);
    }
    EXPECT_EQ(fixture.fixed().tick(), 64U);
    EXPECT_EQ(fixture.fixed().overstep_ns(), 0);
    EXPECT_EQ(fixture.fixed().elapsed_ns(), 1'000'000'000);
}

TEST(Runner, a_long_frame_is_clamped_to_the_frame_limit) {
    Fixture fixture;
    ASSERT_TRUE(fixture.runner.start());
    fixture.runner.update(5'000'000'000);  // 5 s: Bevy's 250 ms cap = 16 ticks
    EXPECT_EQ(fixture.trace().fixed_ticks, 16);
    ASSERT_TRUE(fixture.clock().set_max_frame_delta_ns(1'000'000'000));
    fixture.runner.update(5'000'000'000);
    EXPECT_EQ(fixture.trace().fixed_ticks, 16 + 64);
}

TEST(Runner, one_tick_per_update_ignores_the_real_time) {
    Fixture fixture;
    fixture.runner.set_mode(TimeMode::OneTickPerUpdate);
    ASSERT_TRUE(fixture.runner.start());
    fixture.runner.update(1);
    fixture.runner.update(900'000'000);
    fixture.runner.update(0);
    EXPECT_EQ(fixture.fixed().tick(), 3U);
    EXPECT_EQ(fixture.trace().fixed_ticks, 3);
    EXPECT_EQ(fixture.fixed().overstep_ns(), 0);
}

TEST(Runner, pausing_virtual_time_costs_no_tick_while_frames_keep_running) {
    for (const TimeMode mode : {TimeMode::OneTickPerUpdate, TimeMode::RealTime}) {
        Fixture fixture;
        fixture.runner.set_mode(mode);
        ASSERT_TRUE(fixture.runner.start());
        fixture.runner.update(step);
        fixture.clock().pause();
        for (int frame = 0; frame < 5; ++frame) {
            fixture.runner.update(step);
        }
        EXPECT_EQ(fixture.trace().fixed_ticks, 1);
        EXPECT_EQ(fixture.trace().updates, 6);
        EXPECT_EQ(fixture.app.world().resource<RealTime>().frame_count(), 6U);
        fixture.clock().resume();
        fixture.runner.update(step);
        EXPECT_EQ(fixture.trace().fixed_ticks, 2);
    }
}

void pause_in_pre_update(World& world) {
    world.resource<VirtualTime>().pause();
}

TEST(Runner, a_pause_made_during_the_frame_takes_effect_next_frame_in_both_modes) {
    for (const TimeMode mode : {TimeMode::OneTickPerUpdate, TimeMode::RealTime}) {
        Fixture fixture;
        fixture.app.add_system(Schedule::PreUpdate, system_desc("t.pauser", &pause_in_pre_update));
        fixture.runner.set_mode(mode);
        ASSERT_TRUE(fixture.runner.start());
        fixture.runner.update(step);
        EXPECT_EQ(fixture.trace().fixed_ticks, 1);
        fixture.runner.update(step);
        EXPECT_EQ(fixture.trace().fixed_ticks, 1);
    }
}

TEST(Runner, clock_speed_scales_real_time_ticks) {
    Fixture fixture;
    ASSERT_TRUE(fixture.runner.start());
    ASSERT_TRUE(fixture.clock().set_speed(0.5F));
    for (int frame = 0; frame < 4; ++frame) {
        fixture.runner.update(step);
    }
    EXPECT_EQ(fixture.trace().fixed_ticks, 2);
}

TEST(Runner, a_rewind_keeps_the_overstep_and_the_next_frame_continues_from_it) {
    Fixture fixture;
    ASSERT_TRUE(fixture.runner.start());
    fixture.runner.update(step + 5'000'000);
    fixture.runner.update(step);
    ASSERT_EQ(fixture.fixed().tick(), 2U);
    const DurationNs overstep = fixture.fixed().overstep_ns();
    fixture.fixed().set_tick(0);
    EXPECT_EQ(fixture.fixed().overstep_ns(), overstep);
    fixture.runner.update(step);
    EXPECT_EQ(fixture.fixed().tick(), 1U);
}

TEST(Runner, catch_up_ticks_run_outside_the_accumulator_and_are_marked) {
    Fixture fixture;
    ASSERT_TRUE(fixture.runner.start());
    fixture.runner.update(5'000'000);
    const DurationNs overstep = fixture.fixed().overstep_ns();
    fixture.runner.run_catch_up_ticks(3);
    EXPECT_EQ(fixture.trace().fixed_ticks, 3);
    EXPECT_EQ(fixture.fixed().tick(), 3U);
    EXPECT_EQ(fixture.fixed().overstep_ns(), overstep);
    EXPECT_TRUE(fixture.app.world().resource<const TickContext>().is_live());
}

TEST(Runner, a_start_that_cannot_finish_returns_the_error) {
    App app;
    AppRunner runner(app);
    app.add_system(Schedule::Update, system_desc("bad", nullptr));
    EXPECT_FALSE(runner.start());
}

}  // namespace
