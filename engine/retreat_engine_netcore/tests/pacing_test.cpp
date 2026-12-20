// Clients that tick slower than, faster than or in bursts against the server keep their inputs (port of
// net_pacing.rs and net_slow_clients.rs).
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "mover_game.hpp"

namespace retreat::engine_netcore::testing {
namespace {

constexpr engine_api::DurationNs frame_ns = 13'333'000;  // 75 frames per second

engine_net::LinkConditions link(std::uint32_t latency, std::uint32_t jitter) {
    return {.latency_ticks = latency, .jitter_ticks = jitter, .loss = 0.0F};
}

void run_on_client(NetHarness& harness, std::size_t client, const std::string& line) {
    const auto result = engine_api::run_command_line(harness.client_app(client).world(), line);
    ASSERT_TRUE(result.has_value()) << result.error().message;
}

// Walks client 0's character west for `ticks` server ticks and returns how far the server moved it.
float walk_west(NetHarness& harness, std::uint64_t ticks) {
    const float before = position_x(harness.server_app(), "mover_0");
    run_on_client(harness, 0, "test.axis -1");
    harness.run(ticks);
    run_on_client(harness, 0, "test.axis 0");
    harness.run(40);
    return before - position_x(harness.server_app(), "mover_0");
}

std::uint64_t late_during(NetHarness& harness, std::uint64_t ticks) {
    const std::uint64_t before = harness.server().late_inputs();
    harness.run(ticks);
    return harness.server().late_inputs() - before;
}

std::unique_ptr<NetHarness> with_frames(const ClientFrames& frames, engine_net::LinkConditions conditions,
                                        std::uint64_t settle_ticks = 80) {
    auto harness = mover_harness(2, conditions, 1);
    harness->set_client_frames(0, frames);
    harness->run(settle_ticks);  // time for a few timing reports
    return harness;
}

void expect_walks_its_full_distance(NetHarness& harness) {
    const float walked = walk_west(harness, 48);
    const float expected = mover_speed * 48.0F / 64.0F;
    // Frames quantize when the axis change is seen by up to one frame.
    EXPECT_LT(std::abs(walked - expected), 1.9F) << "walked " << walked;
    EXPECT_GT(walked, expected * 0.7F);
}

TEST(Pacing, ASlowRendererThatLosesTicksEveryFrameKeepsItsInputs) {
    // 400 ms frames of which at most 250 ms are simulated.
    auto harness = with_frames({.every_ticks = 26}, link(3, 1));
    EXPECT_GT(harness->client(0).stats().catch_up_ticks, 0U);
    EXPECT_EQ(harness->client(0).stats().resyncs, 0U);
    expect_walks_its_full_distance(*harness);
    EXPECT_EQ(harness->server().stats().refusals(), 0U) << harness->server().stats().refusal_breakdown();
}

TEST(Pacing, AClockThatDriftsSlowIsCaughtUp) {
    auto harness = with_frames({.speed = 0.8}, link(4, 1));
    EXPECT_GT(harness->client(0).stats().catch_up_ticks, 10U);
    EXPECT_LT(late_during(*harness, 64), 13U);
    expect_walks_its_full_distance(*harness);
}

TEST(Pacing, AHopelessGapJumpsInsteadOfReplayingIt) {
    auto harness = mover_harness(2, link(2, 0), 1);
    harness->set_client_frames(0, {.every_ticks = 1, .max_ticks_per_frame = 0});  // a hidden browser tab
    harness->run(300);  // more than the 256 ticks after which the client jumps
    harness->set_client_frames(0, {});
    harness->run(40);
    EXPECT_GT(harness->client(0).stats().resyncs, 0U);
    EXPECT_GE(harness->client(0).tick(), harness->server().tick());
    expect_walks_its_full_distance(*harness);
}

TEST(Pacing, ALineQueuedJustBeforeAJumpStillReachesTheServer) {
    auto harness = mover_harness(2, link(2, 0), 1);
    harness->set_client_frames(0, {.every_ticks = 1, .max_ticks_per_frame = 0});
    harness->run(300);
    harness->set_client_frames(0, {});
    // The server refuses each marker (not a number) and records it, so each can be told apart.
    std::vector<std::string> markers;
    for (int n = 0; n < 40; ++n) {
        markers.push_back("test.drive marker_" + std::to_string(n) + "_");
        harness->client(0).queue_input(markers.back());
        harness->step();
    }
    harness->run(30);
    EXPECT_GT(harness->client(0).stats().resyncs, 0U);
    const auto& rejected = harness->server().rejected_lines();
    for (const std::string& marker : markers) {
        EXPECT_TRUE(std::ranges::any_of(rejected, [&](const std::string& line) {
            return line.find(marker) != std::string::npos;
        })) << marker;
    }
}

TEST(Pacing, ALateBurstIsSpreadOverTicksSoEveryInputTakesEffect) {
    auto harness = mover_harness(-12, link(3, 0), 1);
    expect_walks_its_full_distance(*harness);
    EXPECT_EQ(late_during(*harness, 64), 0U) << "the lead was corrected";
}

// Client 0 stalls for `frozen` frames, then draws `awake` frames, `times` times over.
void stall(NetHarness& harness, std::uint64_t frozen, std::uint64_t awake, std::uint32_t times) {
    const auto nothing = [](std::uint64_t) {};
    for (std::uint32_t count = 0; count < times; ++count) {
        harness.set_client_frozen(0, true);
        harness.run_frames(frame_ns, frozen, nothing);
        harness.set_client_frozen(0, false);
        harness.run_frames(frame_ns, awake, nothing);
    }
}

// The production burst limits (1024 inputs, 1536 datagrams: sixteen seconds of play) scaled by 1/8, because the
// stalls here are two seconds instead of sixteen: a stall of two seconds must still pass a limiter that would refuse
// the old fixed per-window counts (found by the Rust build, net_slow_clients.rs).
ServerLimits scaled_burst_limits() {
    ServerLimits limits;
    limits.max_input_burst = 128;
    limits.max_datagram_burst = 192;
    return limits;
}

std::unique_ptr<NetHarness> session(engine_net::LinkConditions conditions) {
    auto harness = mover_harness(2, conditions, 1, scaled_burst_limits());
    harness->run_frames(frame_ns, 20, [](std::uint64_t) {});
    return harness;
}

// Stalls of different lengths, each its own test so each stays short. Stalls beyond two seconds are not tested
// (CLAUDE.md, "Rules without a fast test").
void expect_stalls_never_refused(double seconds, std::uint32_t times, std::uint64_t awake) {
    auto harness = session(link(2, 1));
    stall(*harness, static_cast<std::uint64_t>(seconds * 75.0), awake, times);
    EXPECT_EQ(harness->server().stats().refusals(), 0U)
        << seconds << " s stalls: " << harness->server().stats().refusal_breakdown();
}

TEST(SlowClients, AClientThatStallsForHalfASecondIsNeverRefused) {
    expect_stalls_never_refused(0.5, 3, 40);
}

TEST(SlowClients, AClientThatStallsForTwoSecondsIsNeverRefused) {
    expect_stalls_never_refused(2.0, 1, 60);
}

void expect_short_draws_between_stalls_never_refused(std::uint64_t frozen, std::uint64_t awake, std::uint32_t times) {
    auto harness = session(link(3, 1));
    stall(*harness, frozen, awake, times);
    harness->run_frames(frame_ns, 40, [](std::uint64_t) {});
    EXPECT_EQ(harness->server().stats().refusals(), 0U)
        << frozen << " frozen, " << awake << " drawn: " << harness->server().stats().refusal_breakdown();
}

TEST(SlowClients, AClientThatDrawsOneFrameBetweenShortStallsIsNeverRefused) {
    expect_short_draws_between_stalls_never_refused(30, 1, 4);
}

TEST(SlowClients, AClientThatDrawsOneFrameBetweenSecondLongStallsIsNeverRefused) {
    expect_short_draws_between_stalls_never_refused(75, 1, 2);
}

TEST(SlowClients, AClientThatDrawsSeveralFramesBetweenStallsIsNeverRefused) {
    expect_short_draws_between_stalls_never_refused(60, 8, 2);
}

TEST(SlowClients, AClientWhoseDatagramsArriveAllAtOnceIsNeverRefused) {
    auto harness = session(link(2, 0));
    harness->network().set_conditions(link(128, 0), link(2, 0));  // held back for two seconds
    harness->run_frames(frame_ns, 2ULL * 75, [](std::uint64_t) {});
    harness->network().set_conditions(link(2, 0), link(2, 0));
    harness->run_frames(frame_ns, 60, [](std::uint64_t) {});
    EXPECT_EQ(harness->server().stats().refusals(), 0U) << harness->server().stats().refusal_breakdown();
}

TEST(SlowClients, AClientAtSlowFramesCorrectsOnceAFrameNotOnceAState) {
    constexpr std::uint64_t frozen_frames = 40;  // about 34 server ticks a frame
    auto harness = session(link(3, 1));
    std::uint64_t worst = 0;
    for (int frame = 0; frame < 4; ++frame) {
        run_on_client(*harness, 0, frame % 2 == 0 ? "test.axis 1" : "test.axis -1");
        const std::uint64_t before = harness->client(0).stats().replayed_ticks;
        stall(*harness, frozen_frames, 1, 1);
        worst = std::max(worst, harness->client(0).stats().replayed_ticks - before);
    }
    EXPECT_GT(harness->client(0).stats().corrections, 0U) << "late inputs caused corrections";
    // A correction per received state would replay the whole gap once per state; once a frame replays about the
    // gap (34 ticks) twice at most, plus slack.
    EXPECT_LE(worst, (2U * 34U) + 32U) << "one slow frame replayed " << worst << " ticks";
    EXPECT_EQ(harness->server().stats().refusals(), 0U);
}

// A slow software-rendered browser with a module line every tick: a request still reaches the server at once
// (net_harness.rs).
TEST(SlowClients, AClientAtSlowFramesGetsARequestThroughAtOnce) {
    auto harness = mover_harness(2, link(3, 1), 1);
    std::size_t most_waiting = 0;
    const auto slow_frame = [&] {
        harness->set_client_frozen(0, true);
        harness->run_frames(frame_ns, 30, [](std::uint64_t) {});
        harness->set_client_frozen(0, false);
        harness->run_frames(frame_ns, 1, [](std::uint64_t) {});
        most_waiting = std::max(most_waiting, harness->client(0).unacknowledged_inputs());
    };
    for (int frame = 0; frame < 2; ++frame) {
        slow_frame();
    }
    const std::uint64_t asked_at = harness->server().tick();
    harness->client(0).queue_input("test.drive 1");
    harness->client_app(0).world().resource<Axis>().move_x = 1.0F;
    std::optional<std::uint64_t> arrived_at;
    for (int frame = 0; frame < 4 && !arrived_at; ++frame) {
        slow_frame();
        const auto entity = harness->server_app().world().find_by_name("mover_0");
        if (entity && harness->server_app().world().get<const Mover>(*entity).move_x != 0.0F) {
            arrived_at = harness->server().tick();
        }
    }
    ASSERT_TRUE(arrived_at.has_value()) << "up to " << most_waiting << " unacknowledged inputs";
    EXPECT_LE(*arrived_at - asked_at, 96U) << "at most 1.5 s expected";
    EXPECT_LT(most_waiting, 96U);
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
