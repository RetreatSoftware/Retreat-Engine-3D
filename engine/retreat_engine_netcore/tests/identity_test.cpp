// Identity, one connection per player, rejoins and records (tests/engine/net_identity.rs).
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/store_install.hpp"
#include "retreat_engine_store/record_store.hpp"
#include "test_game.hpp"

namespace retreat::engine_netcore {
namespace {

using namespace testing;
using engine_api::NetIdentityDecision;
using engine_api::NetIdentityRequest;

// The token is the player id (a dev login by name); no token is denied.
class NameIsPlayer final : public engine_api::NetIdentityCheck {
public:
    NetIdentityDecision check(const NetIdentityRequest& request) override {
        return request.token.has_value() ? NetIdentityDecision::allow(*request.token)
                                         : NetIdentityDecision::deny("log in with a name");
    }
};

// A check whose backend answers later.
class SlowBackend final : public engine_api::NetIdentityCheck {
public:
    explicit SlowBackend(std::shared_ptr<NetIdentityDecision> answer) : answer_(std::move(answer)) {}
    NetIdentityDecision check(const NetIdentityRequest& /*request*/) override {
        return *answer_;
    }

private:
    std::shared_ptr<NetIdentityDecision> answer_;
};

void identity_game(engine_api::App& app) {
    add_test_game(app);
    app.world().resource<engine_api::NetIdentity>().check = std::make_unique<NameIsPlayer>();
}

// Clients that each wait for a token (none set yet).
std::unique_ptr<NetHarness> waiting_harness(std::uint32_t clients) {
    auto harness = std::make_unique<NetHarness>(config(), clients, &identity_game);
    for (std::uint32_t index = 0; index < clients; ++index) {
        harness->client_app(index).world().resource<engine_api::NetClientIdentity>().wait_for_token = true;
    }
    return harness;
}

void identify(NetHarness& harness, std::size_t client, const std::string& name) {
    ASSERT_TRUE(engine_api::run_command_line(harness.client_app(client).world(), "net.identify " + name).has_value());
}

const Heard& heard(NetHarness& harness) {
    return harness.server_app().world().resource<Heard>();
}

const engine_api::NetPlayerIds& player_ids(NetHarness& harness) {
    return harness.server_app().world().resource<engine_api::NetPlayerIds>();
}

engine_api::NetConnectionState& link_of(NetHarness& harness, std::size_t client) {
    return harness.client_app(client).world().resource<engine_api::NetConnectionState>();
}

TEST(Identity, AClientWaitingForATokenJoinsOnlyOnceItHasOneAndAsThatPlayer) {
    const auto harness = waiting_harness(1);
    harness->run(60);
    EXPECT_FALSE(harness->all_joined()) << "no hello without a token";
    EXPECT_EQ(harness->server().connection_count(), 0U) << "it has not even connected";
    identify(*harness, 0, "alice");
    ASSERT_TRUE(harness->run_until_joined(100));
    harness->run(1);
    EXPECT_EQ(player_ids(*harness).player_of(harness->client(0).id()), "alice");
    EXPECT_TRUE(heard(*harness).rejoined.empty()) << "a first join is no rejoin";
    EXPECT_EQ(link_of(*harness, 0).link, engine_api::NetLink::Joined);
}

TEST(Identity, ASecondConnectionOfTheSamePlayerTakesOverAndTheOlderStaysOut) {
    const auto harness = waiting_harness(2);
    identify(*harness, 0, "alice");
    ASSERT_TRUE(run_until(*harness, 100, [&] { return harness->client(0).joined(); }));
    const std::uint32_t first = harness->client(0).id();
    identify(*harness, 1, "alice");
    ASSERT_TRUE(run_until(*harness, 100, [&] { return !heard(*harness).rejoined.empty(); }));
    const std::uint32_t second = harness->client(1).id();
    harness->run(600);
    EXPECT_NE(first, second);
    EXPECT_EQ(harness->server().client_count(), 1U) << "one connection per player";
    EXPECT_EQ(harness->server().stats().connections_replaced, 1U);
    EXPECT_EQ(harness->server().stats().refusals(), 0U) << "a takeover is no refusal";
    EXPECT_EQ(heard(*harness).joined, (std::vector<std::uint32_t>{first, second}));
    EXPECT_EQ(heard(*harness).left, std::vector<std::uint32_t>{first});
    EXPECT_EQ(heard(*harness).rejoined, (std::vector<std::pair<std::uint32_t, std::uint32_t>>{{second, first}}));
    EXPECT_EQ(player_ids(*harness).client_of("alice"), second);
    // The replaced client was told and does not fight back.
    EXPECT_FALSE(harness->client(0).joined());
    EXPECT_EQ(harness->client(0).stats().reconnects, 0U);
    EXPECT_EQ(link_of(*harness, 0).link, engine_api::NetLink::Lost);
    EXPECT_EQ(link_of(*harness, 0).message, "you joined from another place");
    EXPECT_FALSE(harness->client_app(0).world().resource<engine_api::NetLocalClient>().client_id.has_value());
}

TEST(Identity, APlayerWhoComesBackAfterLeavingIsAnnouncedAsARejoin) {
    const auto harness = waiting_harness(1);
    identify(*harness, 0, "bob");
    ASSERT_TRUE(harness->run_until_joined(100));
    const std::uint32_t first = harness->client(0).id();
    ASSERT_TRUE(engine_api::run_command_line(harness->client_app(0).world(), "quit").has_value());
    ASSERT_TRUE(run_until(*harness, 100, [&] { return harness->server().client_count() == 0; }));
    // A new connection (a reload of the page) with the same login.
    const auto again = harness->network().connect();
    again->send(engine_net::Channel::Unreliable,
                encode_client_message(Hello{.nonce = 77, .token = "bob", .resume_of = std::nullopt}));
    ASSERT_TRUE(run_until(*harness, 100, [&] { return !heard(*harness).rejoined.empty(); }));
    EXPECT_EQ(heard(*harness).left, std::vector<std::uint32_t>{first});
    EXPECT_EQ(heard(*harness).rejoined.front().second, first);
    EXPECT_NE(heard(*harness).rejoined.front().first, first);
    EXPECT_EQ(harness->server().stats().connections_replaced, 0U) << "nothing to take over";
}

TEST(Identity, OnlyTheServerKeepsRecords) {
    engine_api::App app;
    engine_core::install_engine_commands(app, 0);
    engine_core::install_engine_records(app, engine_core::RecordLocation{.files = false, .directory = {}});
    const auto network =
        std::make_shared<engine_net::LoopbackNetwork>(engine_net::LinkConditions{}, engine_net::LinkConditions{}, 1);
    ASSERT_TRUE(app.world().try_resource<engine_store::RecordStore>() != nullptr);
    install_client(app,
                   ClientConfig{.margin_ticks = 2,
                                .nonce = 1,
                                .token = std::nullopt,
                                .reconnect_window_ticks = 1,
                                .reconnect_retry_ticks = 1},
                   [network] { return network->connect(); });
    EXPECT_EQ(app.world().try_resource<engine_store::RecordStore>(), nullptr);
}

TEST(Identity, APendingIdentityHoldsTheJoinUntilTheCheckDecidesAndIsNoRefusal) {
    const auto harness = waiting_harness(1);
    const auto answer = std::make_shared<NetIdentityDecision>(NetIdentityDecision::pending());
    harness->server_app().world().resource<engine_api::NetIdentity>().check = std::make_unique<SlowBackend>(answer);
    identify(*harness, 0, "carol");
    harness->run(100);
    EXPECT_FALSE(harness->all_joined()) << "no welcome while the check is pending";
    EXPECT_GE(harness->server().stats().identity_pending, 3U) << "asked again at every repeated hello";
    EXPECT_EQ(harness->server().stats().refusals(), 0U);
    EXPECT_TRUE(heard(*harness).joined.empty());
    *answer = NetIdentityDecision::allow("p_from_the_platform");
    ASSERT_TRUE(harness->run_until_joined(100));
    EXPECT_EQ(player_ids(*harness).player_of(harness->client(0).id()), "p_from_the_platform")
        << "the player id comes from the check, never the token";
}

TEST(Identity, APendingIdentityThatIsThenDeniedDisconnectsTheClientForGood) {
    const auto harness = waiting_harness(1);
    const auto answer = std::make_shared<NetIdentityDecision>(NetIdentityDecision::pending());
    harness->server_app().world().resource<engine_api::NetIdentity>().check = std::make_unique<SlowBackend>(answer);
    identify(*harness, 0, "carol");
    harness->run(40);
    *answer = NetIdentityDecision::deny("token_used");
    ASSERT_TRUE(run_until(*harness, 100, [&] { return harness->server().stats().identity_denied == 1; }));
    harness->run(400);
    EXPECT_FALSE(harness->all_joined());
    EXPECT_EQ(harness->server().connection_count(), 0U);
    EXPECT_EQ(harness->server().stats().identity_denied, 1U) << "it did not try again";
    EXPECT_EQ(link_of(*harness, 0).message, "the server did not accept this login");
}

}  // namespace
}  // namespace retreat::engine_netcore
