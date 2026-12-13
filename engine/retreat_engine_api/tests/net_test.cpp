// The contract tests of retreat_engine_api/src/net.rs, and the one-tick messages.
#include "retreat_engine_api/net.hpp"

#include <gtest/gtest.h>

namespace retreat::engine_api {
namespace {

TEST(NetContract, AllowedCommandsAreASortedSetAndTheContractRegistersTwiceWithoutError) {
    App app;
    allow_client_command(app, "b.run");
    allow_client_command(app, "a.run");
    allow_client_command(app, "b.run");
    add_net_contract(app);
    ASSERT_TRUE(app.finish().has_value());
    const auto& ids = app.world().resource<NetAllowedCommands>().ids;
    EXPECT_EQ((std::vector<std::string>(ids.begin(), ids.end())), (std::vector<std::string>{"a.run", "b.run"}));
}

TEST(NetContract, TheDefaultIdentityCheckLetsEveryoneInAsAGuest) {
    const NetIdentity identity;
    const NetIdentityDecision decision = identity.check->check({.connection_id = 4, .token = std::nullopt});
    EXPECT_EQ(decision.verdict, NetIdentityVerdict::Allow);
    EXPECT_EQ(decision.player_id, "guest-4");
}

TEST(NetContract, PlayerIdsAreFoundBothWays) {
    NetPlayerIds ids;
    ids.by_client[3] = "alice";
    EXPECT_EQ(ids.player_of(3), "alice");
    EXPECT_EQ(ids.client_of("alice"), 3U);
    EXPECT_EQ(ids.player_of(4), std::nullopt);
    EXPECT_EQ(ids.client_of("bob"), std::nullopt);
}

TEST(NetContract, AClientWaitingForATokenIsReadyOnlyWithOne) {
    NetClientIdentity identity;
    EXPECT_TRUE(identity.ready());
    identity.wait_for_token = true;
    EXPECT_FALSE(identity.ready());
    identity.token = "alice";
    EXPECT_TRUE(identity.ready());
}

TEST(NetContract, TheInputQueueIgnoresLinesUntilTheAppIsAClient) {
    NetInputQueue queue;
    queue.push("lost");
    EXPECT_TRUE(queue.lines.empty());
    queue.accepting = true;
    queue.push("kept");
    EXPECT_EQ(queue.lines, std::vector<std::string>{"kept"});
}

TEST(NetContract, AMessageIsReadInTheTickAfterItWasWrittenAndOnlyThere) {
    App app;
    add_net_contract(app);
    ASSERT_TRUE(app.finish().has_value());
    auto& joined = app.world().resource<TickMessages<NetClientJoined>>();
    joined.write({.client_id = 7});
    EXPECT_TRUE(joined.read().empty());
    app.run_fixed_tick();
    ASSERT_EQ(joined.read().size(), 1U);
    EXPECT_EQ(joined.read().front().client_id, 7U);
    app.run_fixed_tick();
    EXPECT_TRUE(joined.read().empty());
}

}  // namespace
}  // namespace retreat::engine_api
