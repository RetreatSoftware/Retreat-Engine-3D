// Ported from the Rust `net/transport.rs` and `net/link.rs` tests, plus the reliable channel, outages and the
// stale-state rule.
#include "retreat_engine_net/loopback.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <variant>
#include <vector>

#include "retreat_engine_net/state_gate.hpp"
#include "retreat_engine_net/wire.hpp"

namespace {

using namespace retreat::engine_net;

using Bytes = std::vector<std::uint8_t>;

LoopbackNetwork network(std::uint32_t latency, float loss = 0.0F, std::uint32_t jitter = 0) {
    const LinkConditions conditions{.latency_ticks = latency, .jitter_ticks = jitter, .loss = loss};
    return {conditions, conditions, 1};
}

template <typename Event, typename Events>
std::vector<Event> only(const Events& events) {
    std::vector<Event> out;
    for (const auto& event : events) {
        if (const auto* wanted = std::get_if<Event>(&event)) {
            out.push_back(*wanted);
        }
    }
    return out;
}

std::vector<int> delivered(SimulatedLink<int>& link, std::uint64_t until) {
    std::vector<int> out;
    for (std::uint64_t tick = 0; tick <= until; ++tick) {
        for (const int message : link.deliver(tick)) {
            out.push_back(message);
        }
    }
    return out;
}

TEST(SimulatedLink, LatencyDelaysDeliveryByThatManyTicks) {
    SimulatedLink<int> link(LinkKind::Unreliable, {.latency_ticks = 4}, 7);
    link.send(10, 1);
    EXPECT_TRUE(link.deliver(13).empty());
    EXPECT_EQ(link.deliver(14), std::vector<int>{1});
}

TEST(SimulatedLink, JitterReordersUnreliableAndNeverReliableMessages) {
    const LinkConditions conditions{.latency_ticks = 3, .jitter_ticks = 5, .loss = 0.2F};
    SimulatedLink<int> unreliable(LinkKind::Unreliable, conditions, 7);
    SimulatedLink<int> reliable(LinkKind::Reliable, conditions, 7);
    for (int message = 0; message < 200; ++message) {
        unreliable.send(static_cast<std::uint64_t>(message), message);
        reliable.send(static_cast<std::uint64_t>(message), message);
    }
    const auto lossy = delivered(unreliable, 2000);
    EXPECT_LT(lossy.size(), 200U);
    EXPECT_FALSE(std::ranges::is_sorted(lossy));
    const auto whole = delivered(reliable, 2000);
    EXPECT_EQ(whole.size(), 200U);
    EXPECT_TRUE(std::ranges::is_sorted(whole));
}

TEST(SimulatedLink, TheSameSeedDropsTheSameMessages) {
    const auto run = [] {
        SimulatedLink<int> link(LinkKind::Unreliable, {.loss = 0.25F}, 7);
        for (int message = 0; message < 2000; ++message) {
            link.send(0, message);
        }
        return link.deliver(0);
    };
    const auto first = run();
    EXPECT_GT(first.size(), 1400U);
    EXPECT_LT(first.size(), 1600U);
    EXPECT_EQ(first, run());
}

TEST(Loopback, ANewConnectionIsReportedOnceOnBothEnds) {
    auto net = network(0);
    const auto server = net.server();
    const auto client = net.connect();
    EXPECT_EQ(only<ServerConnected>(server->poll()).size(), 1U);
    EXPECT_TRUE(server->poll().empty());
    EXPECT_EQ(only<ClientConnected>(client->poll()).size(), 1U);
    EXPECT_TRUE(client->poll().empty());
}

TEST(Loopback, PacketsTravelBothWaysAfterTheirLatency) {
    auto net = network(2);
    const auto server = net.server();
    const auto client = net.connect();
    (void)server->poll();
    (void)client->poll();
    net.set_tick(10);
    EXPECT_EQ(client->send(Channel::Unreliable, Bytes{1, 2}), SendOutcome::Sent);
    net.set_tick(11);
    EXPECT_TRUE(server->poll().empty());
    net.set_tick(12);
    const auto up = only<ServerPacket>(server->poll());
    ASSERT_EQ(up.size(), 1U);
    EXPECT_EQ(up[0].bytes, (Bytes{1, 2}));
    EXPECT_EQ(server->send(up[0].from, Channel::Reliable, Bytes{9}), SendOutcome::Sent);
    net.set_tick(14);
    const auto down = only<ClientPacket>(client->poll());
    ASSERT_EQ(down.size(), 1U);
    EXPECT_EQ(down[0].channel, Channel::Reliable);
    EXPECT_EQ(server->stats().bytes_sent, 1U);
    EXPECT_EQ(client->stats().bytes_sent, 2U);
}

TEST(Loopback, EachClientHasItsOwnConnectionId) {
    auto net = network(0);
    const auto server = net.server();
    const auto first = net.connect();
    const auto second = net.connect();
    (void)server->poll();
    second->send(Channel::Unreliable, Bytes{7});
    first->send(Channel::Unreliable, Bytes{8});
    const auto packets = only<ServerPacket>(server->poll());
    ASSERT_EQ(packets.size(), 2U);
    EXPECT_EQ(packets[0].from, 0U);
    EXPECT_EQ(packets[1].from, 1U);
    EXPECT_EQ(server->send(5, Channel::Unreliable, Bytes{1}), SendOutcome::NotConnected);
}

TEST(Loopback, OversizedMessagesAreRefusedAndCounted) {
    auto net = network(0);
    const auto server = net.server();
    const auto client = net.connect();
    EXPECT_EQ(client->send(Channel::Unreliable, Bytes(max_unreliable_message_bytes + 1)), SendOutcome::TooLarge);
    EXPECT_EQ(client->send(Channel::Reliable, Bytes(max_unreliable_message_bytes + 1)), SendOutcome::Sent);
    EXPECT_EQ(client->stats().oversized, 1U);
}

TEST(Loopback, ClosingAndDisconnectingAreReportedToTheOtherEndOnly) {
    auto net = network(0);
    const auto server = net.server();
    const auto first = net.connect();
    const auto second = net.connect();
    (void)server->poll();
    (void)first->poll();
    (void)second->poll();
    first->close();
    const auto left = only<ServerDisconnected>(server->poll());
    ASSERT_EQ(left.size(), 1U);
    EXPECT_EQ(left[0].connection, 0U);
    EXPECT_TRUE(first->poll().empty());

    second->send(Channel::Unreliable, Bytes{1});
    server->disconnect(1);
    EXPECT_TRUE(server->poll().empty());
    EXPECT_EQ(only<ClientDisconnected>(second->poll()).size(), 1U);
    EXPECT_EQ(second->send(Channel::Unreliable, Bytes{1}), SendOutcome::NotConnected);
}

TEST(Loopback, ADeferredClientConnectsOnlyOnStart) {
    auto net = network(0);
    const auto server = net.server();
    DeferredClientTransport client([&net] { return net.connect(); });
    EXPECT_TRUE(server->poll().empty());
    EXPECT_EQ(client.send(Channel::Unreliable, Bytes{1}), SendOutcome::NotConnected);
    client.start();
    client.start();
    EXPECT_EQ(only<ServerConnected>(server->poll()).size(), 1U);
}

// The server broadcasts its tick every tick. A 20 s outage holds messages back and releases them late, in an order
// jitter has shuffled: what the client applies only ever moves forward.
TEST(Loopback, AfterAnOutageStaleStateIsNeverApplied) {
    constexpr std::uint64_t outage_start = 500;
    constexpr std::uint64_t outage_end = outage_start + (std::uint64_t{20} * 64);
    auto net = network(3, 0.05F, 6);
    const auto server = net.server();
    const auto client = net.connect();
    (void)server->poll();
    NewestTickGate gate;
    std::uint64_t applied = 0;
    std::uint32_t dropped = 0;
    bool backlogged_while_down = false;
    for (std::uint64_t tick = 1; tick <= 2000; ++tick) {
        net.set_tick(tick);
        if (tick == outage_start) {
            net.set_down(true);
        }
        if (tick == outage_end) {
            net.set_down(false);
        }
        ByteWriter writer;
        write_header(writer);
        writer.write_u64(tick);
        (void)server->poll();
        server->send(0, Channel::Unreliable, writer.bytes());
        backlogged_while_down = backlogged_while_down || server->unreliable_backlogged(0);
        for (const auto& packet : only<ClientPacket>(client->poll())) {
            ByteReader reader(packet.bytes);
            retreat::engine_net::read_header(reader);
            const std::uint64_t state_tick = reader.read_u64("tick");
            ASSERT_TRUE(reader.finish().has_value());
            if (gate.is_stale(state_tick)) {
                ++dropped;
                continue;
            }
            EXPECT_GT(state_tick, applied);
            applied = state_tick;
            gate.applied(state_tick);
        }
    }
    EXPECT_GT(dropped, 0U) << "the late backlog holds stale state";
    EXPECT_GT(applied, 1980U);
    EXPECT_TRUE(backlogged_while_down);
}

}  // namespace
