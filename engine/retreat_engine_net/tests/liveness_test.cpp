#include "retreat_engine_net/liveness.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "retreat_engine_net/state_gate.hpp"

namespace {

using namespace retreat::engine_net;

TEST(Liveness, AHeartbeatIsDueAfterAQuietInterval) {
    LivenessTracker tracker(1000, 5000);
    EXPECT_FALSE(tracker.heartbeat_due(1499));
    EXPECT_TRUE(tracker.heartbeat_due(1500));
    tracker.sent(1500);
    EXPECT_FALSE(tracker.heartbeat_due(1999));
}

TEST(Liveness, SilenceBeyondTheTimeoutGivesUp) {
    LivenessTracker tracker(0, 2000);
    for (std::int64_t now = 500; now <= 2000; now += 500) {
        EXPECT_FALSE(tracker.poll_timed_out(now)) << now;
    }
    EXPECT_TRUE(tracker.poll_timed_out(2500));
    tracker.heard(2400);
    EXPECT_FALSE(tracker.poll_timed_out(3000));
}

TEST(Liveness, OurOwnStallIsNotTheirSilence) {
    LivenessTracker tracker(0, 2000);
    EXPECT_FALSE(tracker.poll_timed_out(30'000));
    EXPECT_FALSE(tracker.poll_timed_out(30'500));
}

TEST(Liveness, OnlyTheOneZeroByteIsAHeartbeat) {
    EXPECT_TRUE(is_heartbeat(heartbeat_message));
    const std::array<std::uint8_t, 2> two{0, 0};
    EXPECT_FALSE(is_heartbeat(two));
}

TEST(StateGate, NothingNotNewerThanTheNewestAppliedPasses) {
    NewestTickGate gate;
    EXPECT_FALSE(gate.is_stale(0));
    gate.applied(10);
    EXPECT_TRUE(gate.is_stale(9));
    EXPECT_TRUE(gate.is_stale(10));
    EXPECT_FALSE(gate.is_stale(11));
    gate.applied(4);
    EXPECT_EQ(gate.newest(), 10U);
}

}  // namespace
