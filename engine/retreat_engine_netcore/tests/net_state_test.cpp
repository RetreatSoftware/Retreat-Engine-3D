// Ports of tests/engine/net_module_state.rs (without private state, task N4), net_projectile.rs (predicted spawns)
// and net_pickups.rs (a late joiner sees bodyless poses).
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "replication_game.hpp"
#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_physics_app/snapshot.hpp"

namespace retreat::engine_netcore::testing {
namespace {

void join(NetHarness& harness) {
    EXPECT_TRUE(harness.run_until_joined(600));
    harness.run(40);
}

HarnessConfig both(std::int64_t margin, engine_net::LinkConditions conditions) {
    return net_config(margin, conditions, conditions, 5);
}

void expect_same_values(NetHarness& harness, std::size_t clients = 2) {
    const auto server = engine_api::read_net_values(harness.server_app().world());
    for (std::size_t index = 0; index < clients; ++index) {
        EXPECT_EQ(engine_api::read_net_values(harness.client_app(index).world()), server) << "client " << index;
        EXPECT_EQ(harness.client(index).stats().refused_rollbacks, 0U);
        EXPECT_EQ(harness.client(index).stats().unusable_values, 0U);
    }
}

void set_health(engine_api::App& app, const std::string& name, std::int32_t points) {
    engine_api::World& world = app.world();
    world.add<Health>(*world.find_by_name(name), Health{.points = points});
}

std::vector<std::uint64_t> corrections(NetHarness& harness) {
    return {harness.client(0).stats().corrections, harness.client(1).stats().corrections};
}

TEST(NetState, PredictedValuesMatchWithoutCorrections) {
    NetHarness harness(both(10, link(5)), 2, &add_game);
    join(harness);
    harness.client(0).queue_input("test.clock match");
    harness.run(60);
    const std::uint64_t before = harness.client(0).stats().corrections;
    harness.client(0).queue_input("test.add hero 5");
    harness.run(200);
    EXPECT_EQ(harness.client(0).stats().corrections, before);
    EXPECT_EQ(health(harness.client_app(0), "hero"), 5);
    EXPECT_EQ(health(harness.client_app(1), "hero"), 5);
}

TEST(NetState, ATickingValueIsPredictedExactly) {
    NetHarness harness(both(1, link()), 2, &add_game);
    join(harness);
    harness.client(0).queue_input("test.clock match");
    harness.run(100);
    const auto before = corrections(harness);
    harness.run(100);
    EXPECT_EQ(corrections(harness), before);
}

TEST(NetState, ServerOnlyDecisionsCorrectTheClientsDespiteLagAndLoss) {
    NetHarness harness(both(10, link(6, 3)), 2, &add_game);
    join(harness);
    harness.client(0).queue_input("test.add hero 100");
    harness.client(1).queue_input("test.add villain 100");
    harness.run(100);
    harness.network().set_conditions(link(6, 3, 0.2F), link(6, 3, 0.2F));
    const auto before = corrections(harness);
    for (const std::int32_t points : {80, 55, 20}) {
        set_health(harness.server_app(), "hero", points);
        harness.run(17);
    }
    harness.run(300);
    for (std::size_t index = 0; index < 2; ++index) {
        EXPECT_GT(corrections(harness)[index], before[index]);
        EXPECT_EQ(health(harness.client_app(index), "hero"), 20);
    }
    expect_same_values(harness);
    const auto settled = corrections(harness);
    harness.run(200);
    EXPECT_EQ(corrections(harness), settled) << "converged for good";
    EXPECT_EQ(hash(harness.client_app(0)), hash(harness.server_app()));
}

TEST(NetState, LateInputsAreCorrectedAndConverge) {
    NetHarness harness(both(-4, link(5, 2)), 2, &add_game);
    join(harness);
    harness.client(0).queue_input("test.clock match");
    harness.run(30);
    for (int count = 0; count < 10; ++count) {
        harness.client(0).queue_input("test.add hero 1");
        harness.client(1).queue_input("test.add hero 10");
        harness.step();
    }
    harness.run(400);
    EXPECT_GT(harness.server().late_inputs(), 0U);
    EXPECT_EQ(health(harness.client_app(0), "hero"), health(harness.server_app(), "hero"));
    EXPECT_EQ(health(harness.client_app(1), "hero"), health(harness.server_app(), "hero"));
    EXPECT_EQ(harness.client(0).stats().refused_rollbacks, 0U);
}

TEST(NetState, ComponentsAddedAndRemovedByTheServerReachTheClients) {
    NetHarness harness(both(10, link(4)), 2, &add_game);
    join(harness);
    harness.client(0).queue_input("test.add hero 1");
    harness.run(100);
    engine_api::World& server = harness.server_app().world();
    const engine_api::Entity hero = *server.find_by_name("hero");
    server.add<Label>(hero, Label{.text = "winner"});
    harness.run(60);
    expect_same_values(harness);
    EXPECT_EQ(engine_api::read_net_values(server).size(), 2U);
    server.remove<Label>(hero);
    harness.run(60);
    expect_same_values(harness);
    EXPECT_EQ(engine_api::read_net_values(harness.client_app(1).world()).size(), 1U);
}

TEST(NetState, RemovedEntitiesAreRetiredAndPurged) {
    NetHarness harness(both(10, link(6, 2, 0.1F)), 2, &add_game);
    join(harness);
    harness.client(0).queue_input("test.add hero 1");
    harness.client(0).queue_input("test.add villain 2");
    harness.run(100);
    harness.client(0).queue_input("net.remove hero");
    engine_api::World& server = harness.server_app().world();
    const engine_api::Entity villain = *server.find_by_name("villain");
    server.add<engine_api::RemoveNetEntity>(villain);
    harness.run(300);
    expect_same_values(harness);
    EXPECT_TRUE(engine_api::read_net_values(server).empty());
    EXPECT_EQ(health(harness.client_app(0), "hero"), -1);
    EXPECT_EQ(health(harness.client_app(1), "villain"), -1);
    harness.run(600);
    EXPECT_FALSE(server.find_by_name("villain").has_value()) << "purged after the rollback window";
}

TEST(NetState, ARemovalTheServerRefusesIsUndone) {
    NetHarness harness(both(10, link(4)), 2, &add_game);
    join(harness);
    harness.client(0).queue_input("test.add hero 7");
    harness.run(200);
    harness.client(0).queue_input("test.forget hero");
    harness.run(200);
    EXPECT_EQ(harness.server().rejected_lines().size(), 1U);
    expect_same_values(harness);
    EXPECT_EQ(health(harness.client_app(0), "hero"), 7);
    const auto settled = corrections(harness);
    harness.run(100);
    EXPECT_EQ(corrections(harness), settled);
}

TEST(NetState, ValuesOnABodyReachClientsThatLackIt) {
    NetHarness harness(both(10, link(4)), 2, &add_game);
    join(harness);
    engine_api::World& server = harness.server_app().world();
    const engine_api::Entity player = *server.spawn_named("player");
    server.add<engine_api::Transform>(player, engine_api::Transform{.translation = {0.0F, 3.0F, 0.0F}});
    server.add<engine_api::PhysicsBody>(player, engine_api::PhysicsBody::dynamic_cube(1.0F));
    server.add<Health>(player, Health{.points = 42});
    harness.run(300);
    expect_same_values(harness);
    const engine_api::World& client = harness.client_app(1).world();
    ASSERT_TRUE(client.find_by_name("player").has_value());
    EXPECT_TRUE(client.has<engine_api::PhysicsBody>(*client.find_by_name("player")));
    EXPECT_EQ(health(harness.client_app(1), "player"), 42);
}

TEST(NetState, ManyValuesAreChunkedAndConvergeWithLoss) {
    NetHarness harness(both(10, link(4, 0, 0.1F)), 2, &add_game);
    join(harness);
    engine_api::World& server = harness.server_app().world();
    for (int index = 0; index < 60; ++index) {
        server.add<Label>(*server.spawn_named("sign_" + std::to_string(index)), Label{.text = std::string(200, 'x')});
    }
    harness.run(900);
    expect_same_values(harness);
    EXPECT_EQ(engine_api::read_net_values(harness.client_app(0).world()).size(), 60U);
    EXPECT_EQ(harness.server().stats().oversized_values, 0U);
}

TEST(NetState, AValueTooLargeForADatagramIsCountedAndNotSent) {
    NetHarness harness(both(10, link()), 2, &add_game);
    join(harness);
    engine_api::World& server = harness.server_app().world();
    server.add<Label>(*server.spawn_named("huge"), Label{.text = std::string(2000, 'x')});
    harness.run(40);
    EXPECT_GT(harness.server().stats().oversized_values, 0U);
    EXPECT_TRUE(engine_api::read_net_values(harness.client_app(0).world()).empty());
}

TEST(NetState, ARewindKeepsAnEntityThatOnlyGotItsFirstValueSince) {
    NetHarness harness(both(10, link(4)), 1, &add_game);
    join(harness);
    engine_api::World& world = harness.client_app(0).world();
    const engine_api::Entity prop = *world.spawn_named("prop");
    const auto snapshot = engine_physics_app::capture_physics(world);
    world.add<Label>(prop, Label{.text = "new"});
    ASSERT_TRUE(engine_physics_app::restore_physics(world, snapshot).has_value());
    EXPECT_TRUE(world.is_alive(prop));
    EXPECT_FALSE(world.has<Label>(prop));
}

TEST(NetState, AValueWhoseNamesDoNotFitAMessageIsCountedAndTheRestStillArrives) {
    NetHarness harness(both(10, link()), 1, &add_game);
    join(harness);
    engine_api::World& server = harness.server_app().world();
    server.add<Label>(*server.spawn_named(std::string(300, 'n')), Label{.text = std::string(900, 'x')});
    server.add<Label>(*server.spawn_named("small"), Label{.text = "y"});
    harness.run(40);
    EXPECT_GT(harness.server().stats().oversized_values, 0U);
    EXPECT_EQ(engine_api::read_net_values(harness.client_app(0).world()).size(), 1U);
}

TEST(NetState, ABroadcastOfMoreThan64MessagesArrives) {
    NetHarness harness(both(10, link()), 1, &add_game);
    join(harness);
    engine_api::World& server = harness.server_app().world();
    for (int index = 0; index < 100; ++index) {
        server.add<Label>(*server.spawn_named("sign_" + std::to_string(index)), Label{.text = std::string(1000, 'x')});
    }
    harness.run(100);
    EXPECT_EQ(engine_api::read_net_values(harness.client_app(0).world()).size(), 100U);
}

std::vector<std::string> shots(engine_api::App& app) {
    std::vector<std::string> names;
    app.world().for_each_named_in_name_order<Shot>([&](engine_api::Entity entity, Shot&) {
        if (live(app.world(), entity)) {
            names.emplace_back(*app.world().name_of(entity));
        }
    });
    return names;
}

// From the shot's birth until it ends, the shooter has exactly one, and it is the same Entity throughout.
void expect_one_shot_from_start_to_end(NetHarness& harness) {
    harness.client(0).queue_input("test.fire");
    harness.step();
    const engine_api::World& client = harness.client_app(0).world();
    ASSERT_EQ(shots(harness.client_app(0)).size(), 1U);
    const engine_api::Entity first = *client.find_by_name(shots(harness.client_app(0)).front());
    for (int tick = 0; tick < 30; ++tick) {
        harness.step();
        const auto names = shots(harness.client_app(0));
        ASSERT_EQ(names.size(), 1U) << "tick " << tick;
        EXPECT_EQ(*client.find_by_name(names.front()), first) << "tick " << tick;
    }
    harness.run(300);
    EXPECT_TRUE(shots(harness.client_app(0)).empty());
    EXPECT_TRUE(shots(harness.server_app()).empty());
}

TEST(PredictedSpawn, StaysOneEntityOnACleanLink) {
    NetHarness harness(both(10, link(4)), 2, &add_game);
    join(harness);
    expect_one_shot_from_start_to_end(harness);
}

TEST(PredictedSpawn, ALateInputDoesNotRemoveOrRestartIt) {
    NetHarness harness(both(-4, link(6)), 2, &add_game);
    join(harness);
    expect_one_shot_from_start_to_end(harness);
    EXPECT_GT(harness.server().late_inputs(), 0U);
}

TEST(PredictedSpawn, JitterAndLostStatesDoNotRemoveOrDuplicateIt) {
    NetHarness harness(both(10, link(4, 3, 0.2F)), 2, &add_game);
    join(harness);
    expect_one_shot_from_start_to_end(harness);
}

TEST(PredictedSpawn, ARefusedShotVanishesAndStaysGone) {
    NetHarness harness(both(10, link(4)), 2, &add_game);
    join(harness);
    // The server does not allow this client to fire.
    harness.server_app().world().resource<engine_api::NetAllowedCommands>().ids.clear();
    harness.client(0).queue_input("test.fire");
    harness.step();
    EXPECT_EQ(shots(harness.client_app(0)).size(), 1U);
    harness.run(80);
    EXPECT_TRUE(shots(harness.client_app(0)).empty());
    harness.run(100);
    EXPECT_TRUE(shots(harness.client_app(0)).empty());
    EXPECT_EQ(harness.client(0).stats().refused_rollbacks, 0U);
}

TEST(PredictedSpawn, TwoShotsKeepTheirOwnEntities) {
    NetHarness harness(both(10, link(4)), 2, &add_game);
    join(harness);
    harness.client(0).queue_input("test.fire");
    harness.run(5);
    harness.client(0).queue_input("test.fire");
    harness.run(5);
    EXPECT_EQ(shots(harness.client_app(0)).size(), 2U);
    harness.run(20);
    EXPECT_EQ(shots(harness.client_app(0)), shots(harness.server_app()));
}

TEST(NetPose, ALateJoinerSeesBodylessEntitiesWhereTheyAreAndDrawsThemInThePast) {
    NetHarness harness(both(2, link(2)), 1, &add_game);
    engine_api::World& server = harness.server_app().world();
    const engine_api::Entity loot = *server.spawn_named("loot");
    server.add<engine_api::NetPose>(loot, engine_api::NetPose{.translation = {4.0F, 1.0F, 2.0F}, .rotation = {}});
    join(harness);
    harness.run(60);
    engine_api::World& client = harness.client_app(0).world();
    const auto found = client.find_by_name("loot");
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(client.get<engine_api::Transform>(*found).translation.x, 4.0F);
    EXPECT_TRUE(client.resource<engine_api::NetViewTick>().view.has_value());
    // Filled each frame just before poses are decided; the harness draws no frames here.
    client.resource<engine_api::DrawnPast>().fill(client);
    EXPECT_TRUE(client.resource<engine_api::DrawnPast>().bodies.contains("loot"));
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
