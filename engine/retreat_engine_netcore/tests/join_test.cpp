// Joining and playing: the handshake and input cases of tests/engine/net_harness.rs that need no physics, and the
// net commands.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "retreat_engine_core/engine_log.hpp"
#include "test_game.hpp"

namespace retreat::engine_netcore {
namespace {

using namespace testing;

std::string run(engine_api::App& app, const std::string& line) {
    const engine_api::CommandResult result = engine_api::run_command_line(app.world(), line);
    return result.has_value() ? std::string() : result.error().message;
}

bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

TEST(Join, TheHandshakeMeasuresTheRoundTripAndSurvivesLoss) {
    NetHarness perfect(config(3), 1, &add_test_game);
    ASSERT_TRUE(perfect.run_until_joined(100));
    EXPECT_GE(perfect.client(0).measured_round_trip(), 6U);
    EXPECT_LE(perfect.client(0).measured_round_trip(), 9U);
    EXPECT_GT(perfect.client(0).tick(), perfect.server().tick()) << "the client runs ahead";
    NetHarness lossy(config(2, 0, 0.7F), 2, &add_test_game);
    EXPECT_TRUE(lossy.run_until_joined(2000));
    EXPECT_EQ(lossy.server().client_count(), 2U);
}

TEST(Join, InputRunsOnTheClientAndOnceOnTheServerAsThatClient) {
    NetHarness harness(config(3, 1), 2, &add_test_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    harness.client(1).queue_input("test.mark hello");
    harness.run(60);
    const std::string expected = std::to_string(harness.client(1).id()) + ":hello";
    EXPECT_EQ(marks(harness.client_app(1)), std::vector<std::string>{expected});
    EXPECT_EQ(marks(harness.server_app()), std::vector<std::string>{expected});
    EXPECT_TRUE(marks(harness.client_app(0)).empty());
    EXPECT_EQ(harness.server().late_inputs(), 0U);
    EXPECT_EQ(harness.client(1).unacknowledged_inputs(), 0U);
    EXPECT_EQ(harness.server().stats().refusals(), 0U) << harness.server().stats().refusal_breakdown();
    EXPECT_GT(harness.client(1).stats().states_received, 0U);
}

TEST(Join, AModulesQueuedLinesGoOutAndLinesMadeBeforeJoiningAreDropped) {
    NetHarness harness(config(), 1, &add_test_game);
    harness.client(0).queue_input("test.mark early");
    harness.client_app(0).world().resource<engine_api::NetInputQueue>().push("test.mark early_queue");
    ASSERT_TRUE(harness.run_until_joined(100));
    harness.client_app(0).world().resource<engine_api::NetInputQueue>().push("test.mark later");
    harness.run(20);
    EXPECT_EQ(marks(harness.server_app()), std::vector<std::string>{"0:later"});
}

TEST(Join, ALineSentOnceRunsOnceDespiteHeavyLoss) {
    NetHarness harness(config(2, 1, 0.5F), 1, &add_test_game);
    ASSERT_TRUE(harness.run_until_joined(2000));
    for (int index = 0; index < 20; ++index) {
        harness.client(0).queue_input("test.mark line" + std::to_string(index));
        harness.run(3);
    }
    ASSERT_TRUE(run_until(harness, 2000, [&] { return marks(harness.server_app()).size() >= 20; }));
    harness.run(100);
    std::vector<std::string> expected;
    expected.reserve(20);
    for (int index = 0; index < 20; ++index) {
        expected.push_back("0:line" + std::to_string(index));
    }
    EXPECT_EQ(marks(harness.server_app()), expected);
    EXPECT_GT(harness.server().stats().inputs_recovered, 0U);
}

TEST(Join, ALineSentDuringAnOutageArrivesWhenTheLinkComesBack) {
    NetHarness harness(config(2), 1, &add_test_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    harness.network().set_down(true);
    harness.client(0).queue_input("test.mark outage");
    harness.run(320);
    EXPECT_TRUE(marks(harness.server_app()).empty());
    harness.network().set_down(false);
    EXPECT_TRUE(run_until(harness, 200, [&] { return !marks(harness.server_app()).empty(); }));
    EXPECT_EQ(marks(harness.server_app()), std::vector<std::string>{"0:outage"});
}

TEST(Join, AMarginBelowTheNeedMakesInputsLate) {
    HarnessConfig late = config(4);
    late.margin_ticks = -4;
    NetHarness harness(late, 1, &add_test_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    harness.run(50);
    EXPECT_GT(harness.server().late_inputs(), 0U);
    EXPECT_TRUE(has(run(harness.server_app(), "assert.net_late_inputs_at_most 0"), "the late input count is"));
    EXPECT_EQ(run(harness.server_app(), "assert.net_late_inputs_at_most 100000"), "");
}

TEST(Join, TheServerRefusesCommandsClientsMayNotRunAndReportsFailures) {
    NetHarness harness(config(), 1, &add_test_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    harness.client(0).queue_input("net.status");
    harness.client(0).queue_input("test.mark");
    harness.run(20);
    ASSERT_EQ(harness.server().rejected_lines().size(), 2U);
    EXPECT_TRUE(has(harness.server().rejected_lines()[0], "command `net.status` is not allowed from clients"));
    EXPECT_TRUE(has(harness.server().rejected_lines()[1], "test.mark"));
    EXPECT_EQ(harness.client(0).rejected_lines().size(), 1U) << "net.status runs on the client, test.mark fails";
}

TEST(Join, NetCommandsSendReportAndCheckRoles) {
    NetHarness harness(config(), 1, &add_test_game);
    engine_api::App& client = harness.client_app(0);
    engine_api::App& server = harness.server_app();
    EXPECT_TRUE(has(run(client, "net.send test.mark a"), "has not joined"));
    EXPECT_TRUE(has(run(client, "assert.net_joined"), "has not joined"));
    ASSERT_TRUE(harness.run_until_joined(100));
    EXPECT_EQ(run(client, "assert.net_joined"), "");
    EXPECT_EQ(run(client, "net.send test.mark a"), "");
    harness.run(20);
    EXPECT_EQ(marks(server), std::vector<std::string>{"0:a"});
    EXPECT_EQ(run(server, "assert.net_clients 1"), "");
    EXPECT_TRUE(has(run(server, "assert.net_clients 2"), "the server knows 1 clients, expected 2"));
    EXPECT_TRUE(has(run(client, "assert.net_clients 1"), "not a network server"));
    EXPECT_TRUE(has(run(server, "net.send test.mark a"), "not a network client"));
    EXPECT_EQ(run(server, "assert.net_player 0 guest-0"), "");
    EXPECT_TRUE(has(run(server, "assert.net_player 0 bob"), "joined as player `guest-0`, expected `bob`"));
    EXPECT_TRUE(has(run(server, "assert.net_player 7 bob"), "joined clients: {0: \"guest-0\"}"));
    EXPECT_EQ(run(server, "assert.net_refusals_at_most 0"), "");
    EXPECT_EQ(run(server, "assert.net_bytes_below sent 1000000"), "");
    EXPECT_TRUE(has(run(client, "assert.net_bytes_below sent 1"), "expected fewer than 1"));
    EXPECT_EQ(run(client, "assert.net_bytes_below sent_new 1000000"), "");
    EXPECT_TRUE(has(run(client, "assert.net_bytes_below sideways 1"), "is not `sent`, `sent_new` or `received`"));
    EXPECT_TRUE(has(run(client, "assert.net_refusals_at_most 0"), "only exists on a network server"));
    EXPECT_EQ(run(server, "net.stats"), "");
    EXPECT_EQ(run(client, "net.status"), "");
    EXPECT_TRUE(has(server.world().resource<engine_core::EngineLog>().lines.back(), "net-send broadcasts="));
}

TEST(Join, BandwidthOfAQuietSessionIsSmall) {
    NetHarness harness(config(), 2, &add_test_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    const std::uint64_t before_sent = harness.server().stats().bytes_sent;
    const std::uint64_t before_received = harness.server().stats().bytes_received;
    harness.run(640);
    // Ten seconds, two clients: a state every second tick, an input every tick.
    EXPECT_LT(harness.server().stats().bytes_sent - before_sent, 2U * 320U * 20U);
    EXPECT_LT(harness.server().stats().bytes_received - before_received, 2U * 640U * 16U);
}

TEST(Quit, AClientThatQuitsIsSeenLeavingAtOnce) {
    NetHarness harness(config(2), 2, &add_test_game);
    ASSERT_TRUE(harness.run_until_joined(100));
    EXPECT_EQ(run(harness.client_app(0), "quit"), "");
    harness.run(5);
    EXPECT_EQ(harness.server().client_count(), 1U);
    EXPECT_EQ(harness.server_app().world().resource<Heard>().left, std::vector<std::uint32_t>{0});
    harness.run(300);
    EXPECT_EQ(harness.client(0).stats().reconnects, 0U) << "a client that quit stays out";
}

}  // namespace
}  // namespace retreat::engine_netcore
