// What a client does when its connection dies without the server ending it (client.hpp): a network outage longer
// than WebRTC survives.
#include <gtest/gtest.h>

#include <string>

#include "test_game.hpp"

namespace retreat::engine_netcore {
namespace {

using namespace testing;
using engine_api::NetLink;

class NameIsPlayer final : public engine_api::NetIdentityCheck {
public:
    engine_api::NetIdentityDecision check(const engine_api::NetIdentityRequest& request) override {
        return engine_api::NetIdentityDecision::allow(request.token.value_or("guest"));
    }
};

void named_game(engine_api::App& app) {
    add_test_game(app);
    app.world().resource<engine_api::NetIdentity>().check = std::make_unique<NameIsPlayer>();
    app.world().resource<engine_api::NetClientIdentity>().token = "dana";
}

const engine_api::NetConnectionState& link(NetHarness& harness) {
    return harness.client_app(0).world().resource<engine_api::NetConnectionState>();
}

// 20 s without a packet, then the connection gives up, as WebRTC's consent check does.
void outage_of_twenty_seconds(NetHarness& harness) {
    harness.network().set_down(true);
    harness.run(std::uint64_t{20} * 64);
    harness.network().disconnect(harness.client(0).id());
}

TEST(Reconnect, AfterATwentySecondOutageTheSamePlayerJoinsAgain) {
    NetHarness harness(config(2), 1, &named_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    const std::uint32_t first = harness.client(0).id();
    outage_of_twenty_seconds(harness);
    harness.run(10);
    EXPECT_EQ(link(harness).link, NetLink::Reconnecting);
    harness.network().set_down(false);
    ASSERT_TRUE(harness.run_until_joined(200));
    harness.client(0).queue_input("test.mark back");
    harness.run(60);
    const std::uint32_t second = harness.client(0).id();
    EXPECT_NE(first, second);
    EXPECT_EQ(link(harness).link, NetLink::Joined);
    EXPECT_EQ(link(harness).joins, 2U);
    EXPECT_GE(harness.client(0).stats().reconnects, 1U);
    EXPECT_EQ(marks(harness.server_app()).back(), std::to_string(second) + ":back");
    EXPECT_GT(harness.client(0).tick(), harness.server().tick()) << "the tick jumped to the server's present";
    const Heard& heard = harness.server_app().world().resource<Heard>();
    ASSERT_EQ(heard.rejoined.size(), 1U);
    EXPECT_EQ(heard.rejoined.front(), (std::pair<std::uint32_t, std::uint32_t>{second, first}));
    EXPECT_EQ(harness.server().stats().refusals(), 0U) << harness.server().stats().refusal_breakdown();
}

TEST(Reconnect, ANetworkThatStaysDownEndsInAClearMessageAfterTheWindow) {
    HarnessConfig short_window = config(2);
    short_window.reconnect_window_ticks = 200;  // the default is 3840
    NetHarness harness(short_window, 1, &named_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    outage_of_twenty_seconds(harness);
    // The attempts connect on the loopback but hear nothing.
    harness.run(short_window.reconnect_window_ticks + 300);
    EXPECT_FALSE(harness.client(0).joined());
    EXPECT_EQ(link(harness).link, NetLink::Lost);
    EXPECT_EQ(link(harness).message, "the connection to the server was lost and could not be made again");
}

TEST(Reconnect, AReconnectNeverTakesOverALaterLogin) {
    NetHarness harness(config(2), 1, &named_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    outage_of_twenty_seconds(harness);
    // While the first client is away, the same player logs in from another place.
    harness.network().set_down(false);
    const auto other = harness.network().connect();
    other->send(engine_net::Channel::Unreliable,
                encode_client_message(Hello{.nonce = 5, .token = "dana", .resume_of = std::nullopt}));
    harness.run(150);
    EXPECT_FALSE(harness.client(0).joined());
    EXPECT_EQ(link(harness).link, NetLink::Lost);
    EXPECT_EQ(link(harness).message, "you joined from another place");
    EXPECT_EQ(harness.server().client_count(), 1U);
}

TEST(Reconnect, AClientThatNeverJoinedDoesNotRetry) {
    NetHarness harness(config(2), 1, &named_game);
    harness.run(1);
    harness.network().disconnect(0);
    harness.run(250);
    EXPECT_EQ(link(harness).link, NetLink::Lost);
    EXPECT_EQ(harness.client(0).stats().reconnects, 0U);
}

}  // namespace
}  // namespace retreat::engine_netcore
