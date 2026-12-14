// Ports: motion_record.rs `constant_speed_is_even_and_a_freeze_is_not`.
#include "retreat_engine_core/motion_record.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <vector>

namespace retreat::engine_core {
namespace {

template <typename Position>
std::vector<MotionSample> walk(Position position) {
    std::vector<MotionSample> samples;
    samples.reserve(100);
    for (std::size_t frame = 0; frame < 100; ++frame) {
        samples.push_back({.time = static_cast<double>(frame) / 60.0, .position = {position(frame), 0.0F, 0.0F}});
    }
    return samples;
}

TEST(MotionRecord, constant_speed_is_even_and_a_freeze_is_not) {
    const auto even = motion_stats(walk([](std::size_t frame) { return static_cast<float>(frame) * 0.1F; }));
    if (!even) {
        FAIL() << "a constant walk has stats";
    }
    EXPECT_LT(even->max_error_ms, 0.01);
    EXPECT_NEAR(even->speed, 6.0, 1e-3);
    EXPECT_EQ(even->uneven_frames, 0U);
    // Every tenth frame stands still, the next one jumps.
    const auto uneven = motion_stats(walk([](std::size_t frame) {
        const std::size_t shown = frame % 10 == 9 ? frame - 1 : frame;
        return static_cast<float>(shown) * 0.1F;
    }));
    if (!uneven) {
        FAIL() << "a freezing walk has stats";
    }
    EXPECT_GT(uneven->max_error_ms, 10.0);
    EXPECT_GE(uneven->uneven_frames, 14U);
    EXPECT_FALSE(motion_stats(walk([](std::size_t) { return 1.0F; })));
}

}  // namespace
}  // namespace retreat::engine_core
