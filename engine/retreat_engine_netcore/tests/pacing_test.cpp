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
    harness.run(300);
    return before - position_x(harness.server_app(), "mover_0");
}

std::uint64_t late_during(NetHarness& harness, std::uint64_t ticks) {
    const std::uint64_t before = harness.server().late_inputs();
    harness.run(ticks);
    return harness.server().late_inputs() - before;
}

std::unique_ptr<NetHarness> with_frames(const ClientFrames& frames, engine_net::LinkConditions conditions) {
    auto harness = mover_harness(2, conditions);
    harness->set_client_frames(0, frames);
    harness->run(600);  // time for a few timing reports
    return harness;
}

void expect_walks_its_full_distance(NetHarness& harness) {
    const float walked = walk_west(harness, 96);
    const float expected = mover_speed * 96.0F / 64.0F;
    // Frames quantize when the axis change is seen by up to one frame.
    EXPECT_LT(std::abs(walked - expected), 1.9F) << "walked " << walked;
    EXPECT_GT(walked, expected * 0.7F);
}

TEST(Pacing, ASlowRendererThatLosesTicksEveryFrameKeepsItsInputs) {
    // 400 ms frames of which at most 250 ms are simulated.
    auto harness = with_frames({.every_ticks = 26}, link(3, 1));
    EXPECT_GT(harness->client(0).stats().catch_up_ticks, 0U);
    EXPECT_EQ(harness->client(0).stats().resyncs, 0U);
    EXPECT_LT(late_during(*harness, 640), 64U);
    expect_walks_its_full_distance(*harness);
    EXPECT_EQ(harness->server().stats().refusals(), 0U) << harness->server().stats().refusal_breakdown();
}

TEST(Pacing, AClockThatDriftsSlowIsCaughtUp) {
    auto harness = with_frames({.speed = 0.8}, link(4, 1));
    EXPECT_GT(harness->client(0).stats().catch_up_ticks, 50U);
    EXPECT_LT(late_during(*harness, 640), 64U);
    expect_walks_its_full_distance(*harness);
}

TEST(Pacing, AClockThatRunsFastIsSlowedBeforeTheServerRefusesIt) {
    auto harness = with_frames({.speed = 1.05}, link(2, 0));
    harness->run(2000);
    const auto lead =
        static_cast<std::int64_t>(harness->client(0).tick()) - static_cast<std::int64_t>(harness->server().tick());
    EXPECT_LT(lead, 20) << "the extra 5% never piles up";
    EXPECT_GE(harness->client(0).pacing().time_scale(), 1.0F - max_slowdown);
    EXPECT_EQ(harness->server().stats().refusals(), 0U);
    expect_walks_its_full_distance(*harness);
}

TEST(Pacing, AHopelessGapJumpsInsteadOfReplayingIt) {
    auto harness = mover_harness(2, link(2, 0));
    harness->set_client_frames(0, {.every_ticks = 1, .max_ticks_per_frame = 0});  // a hidden browser tab
    harness->run(1280);
    harness->set_client_frames(0, {});
    harness->run(300);
    EXPECT_GT(harness->client(0).stats().resyncs, 0U);
    EXPECT_GE(harness->client(0).tick(), harness->server().tick());
    expect_walks_its_full_distance(*harness);
}

TEST(Pacing, ALineQueuedJustBeforeAJumpStillReachesTheServer) {
    auto harness = mover_harness(2, link(2, 0));
    harness->set_client_frames(0, {.every_ticks = 1, .max_ticks_per_frame = 0});
    harness->run(1280);
    harness->set_client_frames(0, {});
    // The server refuses each marker (not a number) and records it, so each can be told apart.
    std::vector<std::string> markers;
    for (int n = 0; n < 300; ++n) {
        markers.push_back("test.drive marker_" + std::to_string(n) + "_");
        harness->client(0).queue_input(markers.back());
        harness->step();
    }
    harness->run(100);
    EXPECT_GT(harness->client(0).stats().resyncs, 0U);
    const auto& rejected = harness->server().rejected_lines();
    // Only the newest rejected lines are kept (256): check those the server can still name.
    for (std::size_t index = markers.size() - 200; index < markers.size(); ++index) {
        EXPECT_TRUE(std::ranges::any_of(rejected, [&](const std::string& line) {
            return line.find(markers[index]) != std::string::npos;
        })) << markers[index];
    }
}

TEST(Pacing, ALateBurstIsSpreadOverTicksSoEveryInputTakesEffect) {
    auto harness = mover_harness(-12, link(3, 0));
    expect_walks_its_full_distance(*harness);
    EXPECT_EQ(late_during(*harness, 320), 0U) << "the lead was corrected";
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

std::unique_ptr<NetHarness> session(engine_net::LinkConditions conditions) {
    auto harness = mover_harness(2, conditions);
    harness->run_frames(frame_ns, 300, [](std::uint64_t) {});
    return harness;
}

TEST(SlowClients, AClientThatStallsForSecondsIsNeverRefused) {
    for (const double seconds : {0.5, 1.5, 2.5, 3.5, 4.5, 6.0}) {
        auto harness = session(link(2, 1));
        stall(*harness, static_cast<std::uint64_t>(seconds * 75.0), 150, 4);
        EXPECT_EQ(harness->server().stats().refusals(), 0U)
            << seconds << " s stalls: " << harness->server().stats().refusal_breakdown();
    }
}

TEST(SlowClients, AClientThatDrawsAFewFramesBetweenLongStallsIsNeverRefused) {
    const std::vector<std::pair<std::uint64_t, std::uint64_t>> cases{{30, 1}, {75, 1}, {150, 2}, {110, 8}, {260, 3}};
    for (const auto& [frozen, awake] : cases) {
        auto harness = session(link(3, 1));
        stall(*harness, frozen, awake, 40);
        harness->run_frames(frame_ns, 600, [](std::uint64_t) {});
        EXPECT_EQ(harness->server().stats().refusals(), 0U)
            << frozen << " frozen, " << awake << " drawn: " << harness->server().stats().refusal_breakdown();
    }
}

TEST(SlowClients, AClientWhoseDatagramsArriveAllAtOnceIsNeverRefused) {
    auto harness = session(link(2, 0));
    harness->network().set_conditions(link(320, 0), link(2, 0));  // held back for five seconds
    harness->run_frames(frame_ns, 5ULL * 75, [](std::uint64_t) {});
    harness->network().set_conditions(link(2, 0), link(2, 0));
    harness->run_frames(frame_ns, 600, [](std::uint64_t) {});
    EXPECT_EQ(harness->server().stats().refusals(), 0U) << harness->server().stats().refusal_breakdown();
}

TEST(SlowClients, AClientAtOneFrameASecondCorrectsOnceAFrameNotOnceAState) {
    auto harness = session(link(3, 1));
    std::uint64_t worst = 0;
    for (int frame = 0; frame < 15; ++frame) {
        run_on_client(*harness, 0, frame % 2 == 0 ? "test.axis 1" : "test.axis -1");
        const std::uint64_t before = harness->client(0).stats().replayed_ticks;
        stall(*harness, 74, 1, 1);
        worst = std::max(worst, harness->client(0).stats().replayed_ticks - before);
    }
    EXPECT_GT(harness->client(0).stats().corrections, 0U) << "late inputs caused corrections";
    EXPECT_LE(worst, (2U * 64U) + 32U) << "one slow frame replayed " << worst << " ticks";
    EXPECT_EQ(harness->server().stats().refusals(), 0U);
}

// A software-rendered browser at about one frame a second with a module line every tick: a request still reaches
// the server at once (net_harness.rs).
TEST(SlowClients, AClientAtOneFrameASecondGetsARequestThroughAtOnce) {
    auto harness = mover_harness(2, link(3, 1));
    std::size_t most_waiting = 0;
    const auto slow_frame = [&] {
        harness->set_client_frozen(0, true);
        harness->run_frames(frame_ns, 74, [](std::uint64_t) {});
        harness->set_client_frozen(0, false);
        harness->run_frames(frame_ns, 1, [](std::uint64_t) {});
        most_waiting = std::max(most_waiting, harness->client(0).unacknowledged_inputs());
    };
    for (int frame = 0; frame < 20; ++frame) {
        slow_frame();
    }
    const std::uint64_t asked_at = harness->server().tick();
    harness->client(0).queue_input("test.drive 1");
    harness->client_app(0).world().resource<Axis>().move_x = 1.0F;
    std::optional<std::uint64_t> arrived_at;
    for (int frame = 0; frame < 30 && !arrived_at; ++frame) {
        slow_frame();
        const auto entity = harness->server_app().world().find_by_name("mover_0");
        if (entity && harness->server_app().world().get<const Mover>(*entity).move_x != 0.0F) {
            arrived_at = harness->server().tick();
        }
    }
    ASSERT_TRUE(arrived_at.has_value()) << "up to " << most_waiting << " unacknowledged inputs";
    EXPECT_LE(*arrived_at - asked_at, 192U) << "at most 3 s expected";
    EXPECT_LT(most_waiting, 192U);
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
