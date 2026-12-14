// The pure pacing rules (port of the unit tests of net/tick_pacing.rs).
#include "retreat_engine_netcore/tick_pacing.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>

namespace retreat::engine_netcore::testing {
namespace {

void report(ClientPacing& pacing, std::int64_t slack, std::uint64_t oldest_tick) {
    pacing.on_report({.slack = slack, .oldest_tick = oldest_tick});
}

TEST(TickPacing, TheWindowKeepsTheSmallestSlackAndOldestTick) {
    InputWindow window;
    EXPECT_FALSE(window.take().has_value());
    window.record(100, 105);
    window.record(101, 99);
    window.record(102, 110);
    EXPECT_EQ(window.take(), (TimingReport{.slack = -2, .oldest_tick = 99}));
    EXPECT_FALSE(window.take().has_value());
}

TEST(TickPacing, LateInputsAreSpreadOnePerTickAndStayInOrder) {
    std::uint64_t end = 0;
    EXPECT_EQ(schedule_input(100, 90, end), 100U);
    EXPECT_EQ(schedule_input(100, 91, end), 101U);
    EXPECT_EQ(schedule_input(100, 92, end), 102U);
    EXPECT_EQ(schedule_input(100, 101, end), 102U) << "not before 92";
    EXPECT_EQ(schedule_input(100, 107, end), 107U);
    EXPECT_EQ(schedule_input(200, 150, end), 200U);
    end = 0;
    std::uint64_t last = 0;
    for (std::uint64_t tick = 0; tick < 100; ++tick) {
        last = std::max(last, schedule_input(500, tick, end));
    }
    EXPECT_EQ(last, 500 + max_late_spread_ticks);
}

TEST(TickPacing, ALateClientCatchesUpOncePerMeasurement) {
    ClientPacing pacing;
    report(pacing, -10, 50);
    EXPECT_EQ(pacing.catch_up(), 18U) << "back to the target, plus one step of cushion";
    report(pacing, -30, 55);
    EXPECT_EQ(pacing.catch_up(), 18U) << "one adjustment at a time";
    pacing.adjusted(78);
    report(pacing, -10, 70);
    EXPECT_EQ(pacing.catch_up(), 0U) << "measured before the adjustment";
    report(pacing, 1, 80);
    EXPECT_EQ(pacing.catch_up(), 10U) << "little room left: topped up before it is late";
}

TEST(TickPacing, AClientOnTimeIsLeftAlone) {
    ClientPacing pacing;
    report(pacing, 0, 10);
    report(pacing, 1, 20);
    report(pacing, 4, 30);
    EXPECT_EQ(pacing.time_scale(), 1.0F);
    EXPECT_EQ(pacing.catch_up(), 0U);
    EXPECT_EQ(pacing.jump(), 0U);
}

TEST(TickPacing, LeadBeyondTheDeadbandSlowsTheClockInProportion) {
    EXPECT_EQ(drain_time_scale(-5, 2), 1.0F);
    EXPECT_EQ(drain_time_scale(4, 2), 1.0F);
    EXPECT_EQ(drain_time_scale(12, 2), 1.0F - (8.0F / 64.0F));
    EXPECT_EQ(drain_time_scale(1000, 2), 0.5F);
    ClientPacing pacing;
    report(pacing, 26, 1);
    EXPECT_EQ(pacing.time_scale(), 1.0F) << "one report is not enough";
    for (std::uint64_t tick = 2; tick <= drain_window_reports; ++tick) {
        report(pacing, 26, tick);
    }
    EXPECT_LT(pacing.time_scale(), 0.75F);
    report(pacing, 3, 9);
    EXPECT_EQ(pacing.time_scale(), 1.0F);
    EXPECT_EQ(pacing.catch_up(), 0U);
}

TEST(TickPacing, ASingleStallBuysLittleLastingLeadAndItWearsOff) {
    ClientPacing pacing;
    report(pacing, -100, 10);
    pacing.adjusted(200);
    EXPECT_EQ(pacing.cushion(), max_cushion_step_ticks);
    for (std::uint64_t index = 0; index < calm_reports_per_cushion_decay * max_cushion_step_ticks; ++index) {
        report(pacing, target_slack_ticks + max_cushion_step_ticks, 300 + index);
    }
    EXPECT_EQ(pacing.cushion(), 0);
    for (std::uint64_t index = 0; index < 40; ++index) {
        report(pacing, -20, 1000 + (index * 100));
        pacing.adjusted(1050 + (index * 100));
    }
    EXPECT_EQ(pacing.cushion(), max_cushion_ticks) << "late again and again: the room grows up to its limit";
}

TEST(TickPacing, AClientHopelesslyBehindJumps) {
    ClientPacing pacing;
    report(pacing, -1000, 20);
    EXPECT_EQ(pacing.jump(), 1002U);
    EXPECT_EQ(pacing.catch_up(), 0U);
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
