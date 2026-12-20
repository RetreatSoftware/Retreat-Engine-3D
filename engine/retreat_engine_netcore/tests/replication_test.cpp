// Port of tests/engine/net_harness.rs (the prediction and replication cases; joins, limits, inputs and stats are
// in the N2 tests). "Converged" here is the stronger state.hash equality.
#include <gtest/gtest.h>

#include <format>
#include <string>
#include <vector>

#include "replication_game.hpp"
#include "retreat_engine_api/character_motion.hpp"

namespace retreat::engine_netcore::testing {
namespace {

using Names = std::vector<std::string>;

void expect_converged(NetHarness& harness, std::size_t clients = 1) {
    for (std::size_t index = 0; index < clients; ++index) {
        EXPECT_EQ(body_names(harness.client_app(index)), body_names(harness.server_app())) << "client " << index;
        EXPECT_EQ(hash(harness.client_app(index)), hash(harness.server_app())) << "client " << index;
    }
}

void join(NetHarness& harness) {
    EXPECT_TRUE(harness.run_until_joined(600));
}

TEST(Prediction, PerfectLinksAlwaysMatchTheServer) {
    NetHarness harness(net_config(1, link(), link()), 1, &add_game);
    join(harness);
    run_plan(harness, two_box_plan(), 100);
    const ClientStats& stats = harness.client(0).stats();
    EXPECT_EQ(harness.server().late_inputs(), 0U);
    EXPECT_EQ(stats.corrections, 0U);
    EXPECT_GT(stats.states_matching, 20U);
    harness.run(60);
    EXPECT_TRUE(harness.server().rejected_lines().empty());
    expect_converged(harness);
}

TEST(Prediction, LatencyWithEnoughLeadStillMatches) {
    NetHarness harness(net_config(10, link(5), link(5)), 1, &add_game);
    join(harness);
    run_plan(harness, two_box_plan(), 150);
    EXPECT_EQ(harness.server().late_inputs(), 0U);
    EXPECT_EQ(harness.client(0).stats().corrections, 0U);
    EXPECT_GT(harness.client(0).stats().states_matching, 20U);
    expect_converged(harness);
}

TEST(Prediction, ALateInputIsCorrectedAndTheClientConverges) {
    NetHarness harness(net_config(-5, link(6), link(2)), 1, &add_game);
    join(harness);
    run_plan(harness, two_box_plan(), 320);
    const ClientStats& stats = harness.client(0).stats();
    EXPECT_GT(harness.server().late_inputs(), 0U);
    EXPECT_GT(stats.corrections, 0U);
    EXPECT_GT(stats.replayed_ticks, 0U);
    EXPECT_EQ(stats.refused_rollbacks, 0U);
    expect_converged(harness);
}

TEST(Prediction, CorrectionsStopOnceTheWorldComesToRest) {
    NetHarness harness(net_config(-5, link(6), link(2)), 1, &add_game);
    join(harness);
    run_plan(harness, two_box_plan(), 100);
    EXPECT_GT(harness.client(0).stats().corrections, 0U) << "late inputs mispredict";
    harness.run(100);
    const std::uint64_t before = harness.client(0).stats().corrections;
    harness.run(64);
    EXPECT_EQ(harness.client(0).stats().corrections, before) << "corrections went on at rest";
    expect_converged(harness);
}

// A bot's way (`--bots`): nothing is predicted, so nothing is ever compared, rewound or replayed, and the client
// still ends with the server's bodies, also through removals.
TEST(Prediction, AClientThatTakesServerValuesNeverReplaysAndFollowsTheServer) {
    NetHarness harness(net_config(6, link(3, 2, 0.1F), link(3, 2, 0.1F)), 1, &add_game);
    harness.client(0).take_server_values();
    join(harness);
    std::vector<PlanLine> plan = two_box_plan();
    plan.push_back({.tick = 60, .line = "physics.remove b"});
    run_plan(harness, plan, 100);
    harness.run(150);
    EXPECT_EQ(harness.client(0).stats().corrections, 0U);
    EXPECT_EQ(harness.client(0).stats().replayed_ticks, 0U);
    EXPECT_GT(harness.client(0).stats().states_matching, 20U);
    EXPECT_EQ(body_names(harness.client_app(0)), (Names{"a"}));
    EXPECT_EQ(body_names(harness.client_app(0)), body_names(harness.server_app()));
    const auto server = read_replicated_state(harness.server_app().world());
    const auto client = read_replicated_state(harness.client_app(0).world());
    ASSERT_EQ(client.bodies.size(), server.bodies.size());
    for (std::size_t index = 0; index < server.bodies.size(); ++index) {
        EXPECT_LT(coresdk_math::length(client.bodies[index].translation - server.bodies[index].translation), 0.05F);
    }
}

TEST(Prediction, ARemovalDuringCorrectionsConverges) {
    NetHarness harness(net_config(-5, link(6), link(2)), 1, &add_game);
    join(harness);
    run_plan(harness,
             {{.tick = 5, .line = "physics.spawn_box a 0 3 0 1"},
              {.tick = 6, .line = "physics.spawn_box b 2 5 0 1"},
              {.tick = 20, .line = "physics.push a 3 0 0"},
              {.tick = 24, .line = "physics.remove b"},
              {.tick = 26, .line = "physics.push a -1 0 1"},
              {.tick = 30, .line = "physics.spawn_box c -2 5 0 1"},
              {.tick = 34, .line = "physics.push c 1 0 0"}},
             250);
    EXPECT_GT(harness.client(0).stats().corrections, 0U);
    EXPECT_EQ(harness.client(0).stats().refused_rollbacks, 0U);
    EXPECT_EQ(body_names(harness.server_app()), (Names{"a", "c"}));
    expect_converged(harness);
}

TEST(Prediction, ALostInputIsUndoneOnTheClient) {
    NetHarness harness(net_config(8, link(2), link(2)), 1, &add_game);
    join(harness);
    harness.network().set_conditions(link(2, 0, 1.0F), link(2));
    run_plan(harness, two_box_plan(), 120);
    EXPECT_TRUE(body_names(harness.server_app()).empty());
    EXPECT_GT(harness.client(0).stats().corrections, 0U);
    expect_converged(harness);
}

TEST(Prediction, ALineSentOnceRunsOnceDespiteHeavyLoss) {
    NetHarness harness(net_config(8, link(2, 1, 0.5F), link(2, 1, 0.5F)), 1, &add_game);
    join(harness);
    run_plan(harness,
             {{.tick = 5, .line = "physics.spawn_box a 0 3 0 1"},
              {.tick = 6, .line = "physics.spawn_box b 2 3 0 1"},
              {.tick = 40, .line = "physics.spawn_box c 4 3 0 1"}},
             200);
    EXPECT_EQ(body_names(harness.server_app()), (Names{"a", "b", "c"}));
    EXPECT_TRUE(harness.server().rejected_lines().empty()) << "a line ran twice";
}

TEST(Prediction, LossLatencyAndJitterBothWaysConvergeToTheSameHash) {
    NetHarness harness(net_config(6, link(3, 4, 0.2F), link(3, 4, 0.2F)), 1, &add_game);
    join(harness);
    run_plan(harness, two_box_plan(), 100);
    harness.network().set_conditions(link(), link());
    harness.run(200);
    expect_converged(harness);
}

TEST(Prediction, TwoClientsSeeEachOthersBodies) {
    NetHarness harness(net_config(8, link(3, 1), link(3, 1)), 2, &add_game);
    join(harness);
    run_plan(harness,
             {{.tick = 5, .client = 0, .line = "physics.spawn_box from_a 0 3 0 1"},
              {.tick = 9, .client = 1, .line = "physics.spawn_box from_b 3 4 0 1"},
              {.tick = 20, .client = 0, .line = "physics.push from_a 2 0 0"},
              {.tick = 24, .client = 1, .line = "physics.push from_b -2 0 0"}},
             150);
    EXPECT_EQ(body_names(harness.client_app(0)), (Names{"from_a", "from_b"}));
    EXPECT_GT(harness.client(0).stats().corrections, 0U);
    EXPECT_GT(harness.client(1).stats().corrections, 0U);
    expect_converged(harness, 2);
}

TEST(Prediction, GroundNormalsThatDifferInLowBitsMatch) {
    const engine_api::CharacterGround mine{.grounded = true, .normal = {0.001F, 1.0F, 0.0F}};
    EXPECT_TRUE(mine.net_matches({.grounded = true, .normal = {0.0F, 1.0F, 0.0F}}));
    EXPECT_FALSE(mine.net_matches({.grounded = false, .normal = {0.001F, 1.0F, 0.0F}}));
}

TEST(Prediction, TheSameSetupGivesTheSameOutcomeTwice) {
    const auto outcome = [] {
        NetHarness harness(net_config(2, link(6, 2, 0.1F), link(2, 2, 0.1F)), 2, &add_game);
        join(harness);
        run_plan(harness,
                 {{.tick = 5, .client = 0, .line = "physics.spawn_box a 0 3 0 1"},
                  {.tick = 7, .client = 1, .line = "physics.spawn_box b 1 4 0 1"},
                  {.tick = 15, .client = 0, .line = "physics.push a 2 0 0"}},
                 100);
        return std::vector<std::uint64_t>{hash(harness.server_app()), hash(harness.client_app(0)),
                                          harness.client(0).stats().corrections,
                                          harness.client(1).stats().replayed_ticks};
    };
    EXPECT_EQ(outcome(), outcome());
}

void spawn_boxes(NetHarness& harness, int count, const std::string& name_prefix = "box_") {
    std::vector<std::string> lines;
    for (int index = 0; index < count; ++index) {
        const float x = (static_cast<float>(index % 10) * 1.2F) - 5.0F;
        const int row = index / 10;
        const float z = (static_cast<float>(row) * 1.2F) - 3.0F;
        lines.push_back(std::format("physics.spawn_box {}{:02} {} 1 {} 0.5", name_prefix, index, x, z));
    }
    for (std::size_t index = 0; index < lines.size(); ++index) {
        harness.client(0).queue_input(lines[index]);
        if (index % 10 == 9) {
            harness.step();
        }
    }
    harness.run(50);
}

TEST(Replication, ManyBodiesAreSentInChunks) {
    NetHarness harness(net_config(8, link(2, 1), link(2, 1)), 2, &add_game);
    join(harness);
    // Long names make one broadcast about 1.6 KB, over the 1100 bytes of a state message and the 1150 of a datagram:
    // it only arrives when it is cut into chunks (a datagram that is too large is refused and counted).
    spawn_boxes(harness, 12, std::string(90, 'b') + "_");
    EXPECT_EQ(body_names(harness.client_app(1)).size(), 12U);
    expect_converged(harness, 2);
}

TEST(Replication, AWorldAtRestCostsASmallFractionOfAFullState) {
    NetHarness harness(net_config(8, link(2, 1), link(2, 1)), 2, &add_game);
    join(harness);
    spawn_boxes(harness, 6);
    harness.run(20);
    const std::uint64_t before = harness.server().stats().bytes_sent;
    harness.run(32);                                                                          // half a second
    const std::uint64_t per_client = (harness.server().stats().bytes_sent - before) / 2 * 2;  // per client per second
    EXPECT_LT(per_client * 10, 6U * 90U * 30U) << per_client << " B/s per client";
    expect_converged(harness, 2);
}

TEST(Replication, DeltasConvergeWithLossAMovingBodyAndARemoval) {
    NetHarness harness(net_config(8, link(2, 1, 0.1F), link(2, 1, 0.1F)), 2, &add_game);
    join(harness);
    spawn_boxes(harness, 5);
    harness.client(0).queue_input("physics.push box_01 4 6 0");
    harness.client(1).queue_input("physics.remove box_03");
    harness.run(150);
    EXPECT_EQ(body_names(harness.server_app()).size(), 4U);
    expect_converged(harness, 2);
}

void spawn_ball(engine_api::World& world, const char* name, float height, engine_api::Replicated replicated) {
    const engine_api::Entity ball = *world.spawn_named(name);
    world.add<engine_api::Transform>(ball, engine_api::Transform{.translation = {0.0F, height, 0.0F}});
    world.add<engine_api::PhysicsBody>(ball, engine_api::PhysicsBody{.shape = engine_api::PhysicsShape::ball(0.5F)});
    world.add<engine_api::Replicated>(ball, replicated);
}

TEST(Replication, ABallTheServerHasIsMadeOnEveryClient) {
    NetHarness harness(net_config(8, link(2, 1), link(2, 1)), 2, &add_game);
    join(harness);
    spawn_ball(harness.server_app().world(), "ball", 6.0F, engine_api::Replicated::full());
    harness.run(150);
    const ReplicatedState state = read_replicated_state(harness.client_app(1).world());
    ASSERT_EQ(state.bodies.size(), 1U);
    EXPECT_EQ(state.bodies[0].description.shape.type, engine_api::PhysicsShapeType::Ball);
    expect_converged(harness, 2);
}

TEST(Replication, APoseOnlyBodyListsOnlyItsPose) {
    NetHarness harness(net_config(8, link(2), link(2)), 1, &add_game);
    join(harness);
    spawn_ball(harness.server_app().world(), "light", 6.0F,
               engine_api::Replicated{.pose = true, .velocity = false, .sleeping = false});
    harness.run(120);
    const ReplicatedState client = read_replicated_state(harness.client_app(0).world());
    const ReplicatedState server = read_replicated_state(harness.server_app().world());
    ASSERT_EQ(client.bodies.size(), 1U);
    EXPECT_FALSE(client.bodies[0].synced.velocity);
    const auto apart = client.bodies[0].translation - server.bodies.at(0).translation;
    EXPECT_LT((apart.x * apart.x) + (apart.y * apart.y) + (apart.z * apart.z), 0.05F * 0.05F);
}

TEST(Replication, ALocalOnlyBodyIsNeitherSentNorRemoved) {
    NetHarness harness(net_config(8, link(2), link(2)), 1, &add_game);
    join(harness);
    spawn_ball(harness.client_app(0).world(), "debris", 4.0F, engine_api::Replicated::local_only());
    harness.run(20);
    run_plan(harness, two_box_plan(), 120);
    EXPECT_GT(harness.client(0).stats().corrections, 0U);
    EXPECT_TRUE(harness.client_app(0).world().find_by_name("debris").has_value());
    EXPECT_FALSE(harness.server_app().world().find_by_name("debris").has_value());
}

TEST(Replication, AnEngineComponentTheServerAddsReachesTheClients) {
    NetHarness harness(net_config(8, link(2), link(2)), 1, &add_game);
    join(harness);
    harness.client(0).queue_input("physics.spawn_box a 0 3 0 1");
    harness.run(60);
    engine_api::World& server = harness.server_app().world();
    server.add<engine_api::Intangible>(*server.find_by_name("a"));
    harness.run(120);
    const engine_api::World& client = harness.client_app(0).world();
    EXPECT_TRUE(client.has<engine_api::Intangible>(*client.find_by_name("a")));
    expect_converged(harness);
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
