// Server hardening (tests/engine/net_server_limits.rs): misbehaving clients are raw loopback connections that send
// hand-made messages. The server counts every refusal and never fails.
#include <gtest/gtest.h>

#include <format>
#include <memory>
#include <string>
#include <vector>

#include "test_game.hpp"

namespace retreat::engine_netcore {
namespace {

using namespace testing;
using engine_net::Channel;
using Raw = std::unique_ptr<engine_net::ClientTransport>;

// Small numbers so a test needs few ticks.
ServerLimits small_limits() {
    ServerLimits limits;
    limits.rate_window_ticks = 8;
    limits.max_datagrams_per_window = 64;
    limits.max_datagram_burst = 64;
    limits.max_inputs_per_window = 16;
    limits.max_input_burst = 16;
    limits.violations_before_mute = 4;
    limits.mute_ticks = 10;
    limits.mutes_before_disconnect = 2;
    limits.join_timeout_ticks = 30;
    return limits;
}

std::unique_ptr<NetHarness> harness_with(const ServerLimits& limits, std::uint32_t clients) {
    HarnessConfig settings = config();
    settings.limits = limits;
    auto harness = std::make_unique<NetHarness>(settings, clients, &add_test_game);
    EXPECT_TRUE(harness->run_until_joined(100)) << "the honest clients must join";
    return harness;
}

void send(const Raw& raw, const std::vector<std::uint8_t>& bytes, Channel channel = Channel::Unreliable) {
    raw->send(channel, bytes);
}

std::vector<std::uint8_t> hello(std::optional<std::string> token = std::nullopt) {
    return encode_client_message(Hello{.nonce = 9, .token = std::move(token), .resume_of = std::nullopt});
}

InputEntry entry(std::uint64_t seq, std::uint64_t tick, const std::string& line) {
    return InputEntry{.seq = seq, .tick = tick, .lines = {line}};
}

std::vector<std::uint8_t> input(std::uint64_t tick, std::uint64_t newest, std::vector<InputEntry> entries) {
    return encode_client_message(Input{.tick = tick, .newest = newest, .entries = std::move(entries)});
}

// One input, always number 1: these tests count messages.
std::vector<std::uint8_t> one_input(std::uint64_t tick, const std::string& line) {
    return input(tick, 1, {entry(1, tick, line)});
}

Raw joined_raw(NetHarness& harness) {
    Raw raw = harness.network().connect();
    send(raw, hello());
    harness.run(2);
    return raw;
}

TEST(ServerLimits, AnOversizedMessageAndTheReliableChannelAreCountedAndDropped) {
    const auto harness = harness_with(small_limits(), 0);
    const Raw raw = harness->network().connect();
    send(raw, std::vector<std::uint8_t>(5000, 7), Channel::Reliable);
    send(raw, hello(), Channel::Reliable);
    harness->run(2);
    EXPECT_EQ(harness->server().stats().datagrams_too_large, 1U);
    EXPECT_EQ(harness->server().stats().datagrams_wrong_channel, 1U);
    EXPECT_EQ(harness->server().client_count(), 0U);
    EXPECT_EQ(harness->server().connection_count(), 1U);
}

TEST(ServerLimits, GarbageGetsAConnectionMutedAndThenDisconnected) {
    const auto harness = harness_with(small_limits(), 1);
    const Raw raw = harness->network().connect();
    for (std::uint8_t tick = 0; tick < 40; ++tick) {
        send(raw, {});
        send(raw, {250, 1, 2, 3});
        send(raw, {engine_net::wire_version, 255, 255, 255, 255, 255, 255, 1});
        send(raw, std::vector<std::uint8_t>(20, tick));
        harness->step();
    }
    const ServerStats& stats = harness->server().stats();
    EXPECT_EQ(stats.connections_muted, 2U) << "muted twice, then kicked";
    EXPECT_EQ(stats.connections_kicked, 1U);
    EXPECT_GT(stats.datagrams_muted, 0U);
    EXPECT_GE(harness->server().undecodable_packets(), 8U);
    EXPECT_EQ(harness->server().connection_count(), 1U);
    EXPECT_TRUE(harness->all_joined());
    send(raw, {1, 2, 3});
    harness->run(2);
    EXPECT_EQ(harness->server().stats().connections_kicked, 1U);
}

TEST(ServerLimits, FloodingInputsIsRateLimitedAndDoesNotDisturbAnHonestClient) {
    const auto harness = harness_with(small_limits(), 1);
    const Raw raw = joined_raw(*harness);
    for (int round = 0; round < 30; ++round) {
        const std::uint64_t tick = harness->server().tick() + 3;
        for (int count = 0; count < 5; ++count) {
            send(raw, one_input(tick, "test.mark flood"));
        }
        harness->step();
    }
    EXPECT_GT(harness->server().stats().inputs_rate_limited, 0U) << harness->server().stats().refusal_breakdown();
    EXPECT_TRUE(harness->all_joined());
}

TEST(ServerLimits, TooManyLinesALongLineOrAWildTickAreRefusedAndCounted) {
    const ServerLimits limits = small_limits();
    const auto harness = harness_with(limits, 0);
    const Raw raw = joined_raw(*harness);
    const std::uint64_t now = harness->server().tick();
    InputEntry many = entry(1, now + 2, "test.mark evil");
    many.lines.resize(limits.max_lines_per_input + 1, "test.mark evil");
    send(raw, input(now + 2, 1, {many}));
    send(raw, one_input(now + 2, "test.mark " + std::string(limits.max_line_bytes, 'x')));
    send(raw, one_input(now + limits.max_ticks_ahead + 100, "test.mark far"));
    send(raw, one_input(UINT64_MAX, "test.mark far"));
    harness->run(2);
    EXPECT_EQ(harness->server().stats().inputs_bad_shape, 2U) << harness->server().stats().refusal_breakdown();
    EXPECT_EQ(harness->server().stats().inputs_bad_tick, 2U);
    harness->run(limits.max_ticks_ahead + 200);
    EXPECT_TRUE(marks(harness->server_app()).empty()) << "a refused input never reaches the command layer";
    send(raw, one_input(harness->server().tick(), "test.mark late"));
    harness->run(3);
    EXPECT_EQ(harness->server().late_inputs(), 1U);
    EXPECT_EQ(marks(harness->server_app()).size(), 1U);
}

TEST(ServerLimits, InputsAheadOfTheirMessageOutOfOrderOrMisnumberedAreRefused) {
    const ServerLimits limits = small_limits();
    const auto harness = harness_with(limits, 0);
    const Raw raw = joined_raw(*harness);
    const std::uint64_t now = harness->server().tick() + 2;
    send(raw, input(now, 1, {entry(1, now + 50, "test.mark ahead")}));
    send(raw, input(now, 2, {entry(1, now, "test.mark second"), entry(2, now - 1, "test.mark first")}));
    send(raw, input(now, 3, {entry(1, now - 2, "test.mark gap_a"), entry(3, now - 1, "test.mark gap_b")}));
    harness->run(limits.rate_window_ticks * 2);
    send(raw, input(now, 1, {entry(2, now, "test.mark above")}));
    send(raw, input(now, 0, {entry(0, now, "test.mark zero")}));
    harness->run(80);
    EXPECT_EQ(harness->server().stats().inputs_bad_tick, 5U);
    EXPECT_TRUE(marks(harness->server_app()).empty());
    const std::uint64_t later = harness->server().tick() + 2;
    send(raw, one_input(later, "test.mark fine"));
    harness->run(4);
    EXPECT_EQ(marks(harness->server_app()).size(), 1U) << "the refused ones acknowledged nothing";
}

TEST(ServerLimits, ConnectionsBeyondTheCapAreRefused) {
    ServerLimits limits = small_limits();
    limits.max_connections = 2;
    const auto harness = harness_with(limits, 1);
    const Raw second = harness->network().connect();
    const Raw third = harness->network().connect();
    harness->run(2);
    EXPECT_EQ(harness->server().connection_count(), 2U);
    EXPECT_EQ(harness->server().stats().connections_refused_full, 1U);
    send(third, hello());
    harness->run(2);
    EXPECT_EQ(harness->server().client_count(), 1U);
}

TEST(ServerLimits, AConnectionThatNeverSaysHelloIsDroppedAfterTheJoinTimeout) {
    const ServerLimits limits = small_limits();
    const auto harness = harness_with(limits, 1);
    const Raw silent = harness->network().connect();
    harness->run(2);
    EXPECT_EQ(harness->server().connection_count(), 2U);
    harness->run(limits.join_timeout_ticks + 2);
    EXPECT_EQ(harness->server().stats().join_timeouts, 1U);
    EXPECT_EQ(harness->server().connection_count(), 1U);
    EXPECT_TRUE(harness->all_joined()) << "a joined client is never timed out";
}

TEST(ServerLimits, TheDefaultCheckLetsGuestsInAndALongTokenIsRefused) {
    const ServerLimits limits = small_limits();
    const auto harness = harness_with(limits, 1);
    const auto& ids = harness->server_app().world().resource<engine_api::NetPlayerIds>();
    EXPECT_EQ(ids.player_of(0), "guest-0");
    const Raw raw = harness->network().connect();
    send(raw, hello(std::string(limits.max_token_bytes + 1, 't')));
    harness->run(2);
    EXPECT_EQ(harness->server().stats().tokens_too_long, 1U);
    EXPECT_EQ(harness->server().client_count(), 1U);
}

TEST(ServerLimits, AClientFarBehindIsDroppedInputByInputButNeverKicked) {
    const ServerLimits limits = small_limits();
    const auto harness = harness_with(limits, 0);
    const Raw raw = joined_raw(*harness);
    harness->run(limits.max_ticks_behind + 50);
    for (std::uint32_t count = 0; count < limits.violations_before_mute * 3; ++count) {
        send(raw, one_input(1, "test.mark slow"));
        harness->step();
    }
    EXPECT_EQ(harness->server().stats().inputs_too_old, std::uint64_t{limits.violations_before_mute} * 3);
    EXPECT_EQ(harness->server().stats().connections_muted, 0U);
    EXPECT_EQ(harness->server().client_count(), 1U);
}

TEST(ServerLimits, LateInputsRunOnePerTickAndStayInOrder) {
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
        last = schedule_input(500, tick, end);
    }
    EXPECT_EQ(last, 532U);
}

}  // namespace
}  // namespace retreat::engine_netcore
