// FixedTime and VirtualTime rules. Rust: Time<Fixed> 64 Hz, "Even motion on screen" (rewind keeps the overstep).
#include "retreat_engine_api/time.hpp"

#include <gtest/gtest.h>

#include <limits>

namespace {

using retreat::engine_api::default_fixed_timestep_ns;
using retreat::engine_api::FixedTime;
using retreat::engine_api::TimeErrorCode;
using retreat::engine_api::VirtualTime;

TEST(Time, the_default_timestep_is_exactly_one_sixty_fourth_of_a_second) {
    const FixedTime time;
    EXPECT_EQ(time.timestep_ns() * 64, 1'000'000'000);
    EXPECT_EQ(time.timestep_seconds(), 0.015625F);
}

TEST(Time, tick_counts_started_ticks_and_elapsed_is_exact) {
    FixedTime time;
    for (int tick = 0; tick < 64; ++tick) {
        time.begin_tick();
    }
    EXPECT_EQ(time.tick(), 64U);
    EXPECT_EQ(time.elapsed_ns(), 1'000'000'000);
}

TEST(Time, restoring_simulation_time_never_touches_the_overstep) {
    FixedTime time;
    time.begin_tick();
    time.begin_tick();
    time.set_overstep_ns(4'000'000);
    time.set_tick(1);
    EXPECT_EQ(time.tick(), 1U);
    EXPECT_EQ(time.elapsed_ns(), default_fixed_timestep_ns);
    EXPECT_EQ(time.overstep_ns(), 4'000'000);
}

TEST(Time, an_invalid_timestep_is_refused_with_the_reason) {
    FixedTime time;
    const auto result = time.set_timestep_ns(0);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, TimeErrorCode::InvalidTimestep);
    EXPECT_EQ(time.timestep_ns(), default_fixed_timestep_ns);
}

TEST(Time, a_real_frame_is_clamped_scaled_and_zero_while_paused) {
    VirtualTime clock;
    EXPECT_EQ(clock.scale_real_delta(10'000'000), 10'000'000);
    EXPECT_EQ(clock.scale_real_delta(900'000'000), 250'000'000);
    ASSERT_TRUE(clock.set_max_frame_delta_ns(1'000'000'000));
    EXPECT_EQ(clock.scale_real_delta(900'000'000), 900'000'000);
    ASSERT_TRUE(clock.set_speed(0.5F));
    EXPECT_EQ(clock.scale_real_delta(10'000'000), 5'000'000);
    clock.pause();
    EXPECT_EQ(clock.scale_real_delta(10'000'000), 0);
    clock.resume();
    EXPECT_EQ(clock.scale_real_delta(-5), 0);
}

TEST(Time, invalid_speed_and_frame_limits_are_refused) {
    VirtualTime clock;
    EXPECT_FALSE(clock.set_speed(-1.0F));
    EXPECT_FALSE(clock.set_speed(1000.0F));
    EXPECT_FALSE(clock.set_speed(std::numeric_limits<float>::quiet_NaN()));
    EXPECT_FALSE(clock.set_max_frame_delta_ns(0));
    EXPECT_EQ(clock.speed(), 1.0F);
}

}  // namespace
