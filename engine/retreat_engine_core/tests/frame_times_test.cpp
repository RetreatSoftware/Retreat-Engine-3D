// Ported from the two tests of `perf.rs`.
#include "retreat_engine_core/frame_times.hpp"

#include <gtest/gtest.h>

namespace retreat::engine_core {
namespace {

TEST(FrameTimes, summary_averages_and_finds_the_maximum) {
    FrameTimes times;
    EXPECT_FALSE(times.summary());
    times.record(10.0);
    times.record(30.0);
    ASSERT_TRUE(times.summary().has_value());
    const FrameTimeSummary summary = times.summary().value_or(FrameTimeSummary{});
    EXPECT_EQ(summary.frames, 2U);
    EXPECT_DOUBLE_EQ(summary.average_ms, 20.0);
    EXPECT_DOUBLE_EQ(summary.max_ms, 30.0);
}

TEST(FrameTimes, the_window_keeps_only_the_latest_frames) {
    FrameTimes times;
    times.record(1000.0);
    for (std::size_t i = 0; i < frame_time_window; ++i) {
        times.record(5.0);
    }
    ASSERT_TRUE(times.summary().has_value());
    const FrameTimeSummary summary = times.summary().value_or(FrameTimeSummary{});
    EXPECT_EQ(summary.frames, frame_time_window);
    EXPECT_DOUBLE_EQ(summary.max_ms, 5.0) << "the old slow frame left the window";
}

}  // namespace
}  // namespace retreat::engine_core
