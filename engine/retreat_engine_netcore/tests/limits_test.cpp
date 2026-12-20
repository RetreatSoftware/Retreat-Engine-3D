// The tests of net/limits.rs.
#include "retreat_engine_netcore/limits.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace retreat::engine_netcore {
namespace {

ServerLimits small_limits() {
    ServerLimits limits;
    limits.rate_window_ticks = 10;
    limits.max_datagrams_per_window = 5;
    limits.max_datagram_burst = 5;
    limits.max_inputs_per_window = 3;
    limits.max_input_burst = 3;
    limits.violations_before_mute = 4;
    limits.mute_ticks = 20;
    limits.mutes_before_disconnect = 2;
    return limits;
}

constexpr Verdict accepted{.kind = VerdictKind::Accept, .refusal = Refusal::Muted};

Verdict refused(Refusal refusal) {
    return Verdict{.kind = VerdictKind::Refuse, .refusal = refusal};
}

TEST(Limits, AWellBehavedConnectionIsNeverRefused) {
    ServerLimits limits = small_limits();
    limits.max_datagrams_per_window = 10;
    limits.max_datagram_burst = 10;
    limits.max_inputs_per_window = 10;
    limits.max_input_burst = 10;
    ConnectionGuard guard(0);
    for (std::uint64_t tick = 0; tick < 100; ++tick) {
        EXPECT_EQ(guard.admit_datagram(limits, tick, 100), accepted);
        EXPECT_EQ(guard.admit_input(limits, tick), accepted);
    }
}

TEST(Limits, AnOversizedDatagramIsRefused) {
    const ServerLimits limits = small_limits();
    ConnectionGuard guard(0);
    EXPECT_EQ(guard.admit_datagram(limits, 0, limits.max_datagram_bytes + 1), refused(Refusal::DatagramTooLarge));
    EXPECT_EQ(guard.admit_datagram(limits, 0, limits.max_datagram_bytes), accepted);
}

TEST(Limits, DatagramsOverTheBurstAreRefusedUntilTheBucketRefills) {
    const ServerLimits limits = small_limits();
    ConnectionGuard guard(0);
    for (int count = 0; count < 5; ++count) {
        EXPECT_EQ(guard.admit_datagram(limits, 1, 10), accepted);
    }
    EXPECT_EQ(guard.admit_datagram(limits, 1, 10), refused(Refusal::DatagramRate));
    EXPECT_EQ(guard.admit_datagram(limits, 10, 10), accepted);
}

TEST(Limits, InputsOverTheWindowLimitAreRefused) {
    const ServerLimits limits = small_limits();
    ConnectionGuard guard(0);
    for (int count = 0; count < 3; ++count) {
        EXPECT_EQ(guard.admit_input(limits, 1), accepted);
    }
    EXPECT_EQ(guard.admit_input(limits, 1), refused(Refusal::InputRate));
}

TEST(Limits, AQuietConnectionMaySendABurstButAFloodGetsOnlyTheRate) {
    const ServerLimits limits;
    ConnectionGuard guard(0);
    for (std::uint32_t count = 0; count < limits.max_input_burst; ++count) {
        EXPECT_EQ(guard.admit_input(limits, 1000), accepted);
    }
    EXPECT_EQ(guard.admit_input(limits, 1000), refused(Refusal::InputRate));
    const std::uint64_t per_tick = limits.max_inputs_per_window / limits.rate_window_ticks;
    for (std::uint64_t tick = 1001; tick < 1010; ++tick) {
        ConnectionGuard now = guard;
        for (std::uint64_t count = 0; count < per_tick; ++count) {
            EXPECT_EQ(now.admit_input(limits, tick), accepted);
        }
        EXPECT_NE(now.admit_input(limits, tick), accepted);
        for (std::uint64_t count = 0; count < per_tick; ++count) {
            EXPECT_EQ(guard.admit_input(limits, tick), accepted);
        }
    }
}

TEST(Limits, RepeatOffendersAreMutedThenDisconnected) {
    const ServerLimits limits = small_limits();
    ConnectionGuard guard(0);
    for (int count = 0; count < 4; ++count) {
        EXPECT_EQ(guard.violation(limits, 1, Refusal::Undecodable), refused(Refusal::Undecodable));
    }
    EXPECT_EQ(guard.mutes(), 1U);
    EXPECT_TRUE(guard.is_muted(2));
    EXPECT_EQ(guard.admit_datagram(limits, 2, 10), refused(Refusal::Muted));
    EXPECT_EQ(guard.admit_datagram(limits, 21, 10), accepted);
    for (int count = 0; count < 3; ++count) {
        EXPECT_EQ(guard.violation(limits, 22, Refusal::InputShape), refused(Refusal::InputShape));
    }
    EXPECT_EQ(guard.violation(limits, 22, Refusal::InputShape),
              (Verdict{.kind = VerdictKind::Disconnect, .refusal = Refusal::InputShape}));
}

TEST(Limits, ViolationsSpreadOverManyWindowsNeverMute) {
    const ServerLimits limits = small_limits();
    ConnectionGuard guard(0);
    for (std::uint64_t window = 0; window < 20; ++window) {
        const std::uint64_t tick = window * 10;
        EXPECT_EQ(guard.admit_datagram(limits, tick, 10), accepted);
        EXPECT_EQ(guard.violation(limits, tick, Refusal::Undecodable), refused(Refusal::Undecodable));
    }
    EXPECT_EQ(guard.mutes(), 0U);
}

TEST(Limits, InputContentIsCheckedForShapeAndTick) {
    const ServerLimits limits;
    const std::vector<std::string> ok{"physics.push a 1 0 0"};
    EXPECT_EQ(check_input_content(limits, 100, 110, ok), std::nullopt);
    EXPECT_EQ(check_input_content(limits, 100, 50, ok), std::nullopt);
    const std::vector<std::string> many(limits.max_lines_per_input + 1, "wait 1");
    EXPECT_EQ(check_input_content(limits, 100, 100, many), Refusal::InputShape);
    const std::vector<std::string> long_line{std::string(limits.max_line_bytes + 1, 'x')};
    EXPECT_EQ(check_input_content(limits, 100, 100, long_line), Refusal::InputShape);
    EXPECT_EQ(check_input_content(limits, 100, 100 + limits.max_ticks_ahead + 1, ok), Refusal::InputTick);
    EXPECT_EQ(check_input_content(limits, 10'000, 10'000 - limits.max_ticks_behind - 1, ok), Refusal::InputTooOld);
    EXPECT_EQ(check_input_content(limits, 100, UINT64_MAX, ok), Refusal::InputTick);
}

// The slow-client tests run with burst limits scaled down; this pins the production ones: an honest client that stalls
// for 2.5 s and catches up (160 inputs, 160 datagrams of one tick each, plus its normal traffic) must fit the burst.
TEST(ServerLimitDefaults, AStallOfSecondsFitsTheProductionBurst) {
    const ServerLimits limits;
    constexpr std::uint32_t ticks_in_stall = 160;  // 2.5 s at 64 ticks
    EXPECT_GE(limits.max_input_burst, ticks_in_stall * 4);
    EXPECT_GE(limits.max_datagram_burst, ticks_in_stall * 4);
}

}  // namespace
}  // namespace retreat::engine_netcore
