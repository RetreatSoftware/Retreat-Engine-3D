// Interest zones, private state and server-driven entities over the in-process harness (ports of
// tests/engine/net_interest.rs and net_module_state.rs's private-state case), convergence under a small budget with
// loss, and the interest grid against the per-entity rule (port of net/interest_grid.rs's property test).
#include <gtest/gtest.h>

#include <format>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "replication_game.hpp"
#include "retreat_coresdk_rng/rng.hpp"
#include "retreat_engine_api/net_interest.hpp"
#include "retreat_engine_netcore/interest_grid.hpp"

namespace retreat::engine_netcore::testing {
namespace {

using engine_api::Entity;
using engine_api::NetInterestRadius;
using engine_api::NetInterestZone;
using engine_api::NetViewer;
using engine_api::Transform;

HarnessConfig interest_config() {
    HarnessConfig config = net_config(8, link(3), link(3), 9);
    return config;
}

struct Game {
    NetHarness harness;

    explicit Game(const HarnessConfig& config = interest_config()) : harness(config, 2, &add_game) {
        EXPECT_TRUE(harness.run_until_joined(600));
        harness.run(40);
    }

    engine_api::World& server() {
        return harness.server_app().world();
    }
    engine_api::World& client(std::size_t index) {
        return harness.client_app(index).world();
    }

    void radius(float metres) {
        server().insert_resource(NetInterestRadius{.radius = metres});
    }

    // A bodyless thing at `x` in `zone` (empty: unzoned).
    Entity thing(const std::string& name, const std::string& zone, float x, std::int32_t value) {
        const Entity entity = *server().spawn_named(name);
        server().add<Health>(entity, Health{.points = value});
        server().add<Transform>(entity, Transform{.translation = {x, 0.0F, 0.0F}});
        if (!zone.empty()) {
            server().add<NetInterestZone>(entity, NetInterestZone{.zone = zone});
        }
        return entity;
    }

    void place(Entity entity, const std::string& zone, float x) {
        server().add<Transform>(entity, Transform{.translation = {x, 0.0F, 0.0F}});
        server().add<NetInterestZone>(entity, NetInterestZone{.zone = zone});
    }

    Entity viewer(std::size_t index, const std::string& zone, float x) {
        const Entity entity = *server().spawn_named(std::format("viewer_{}", index));
        place(entity, zone, x);
        server().add<NetViewer>(entity, NetViewer{.client_id = harness.client(index).id()});
        return entity;
    }

    std::int32_t seen(std::size_t index, const std::string& name) {
        return health(harness.client_app(index), name);
    }

    void expect_no_refused_rollbacks() {
        for (std::size_t index = 0; index < 2; ++index) {
            EXPECT_EQ(harness.client(index).stats().refused_rollbacks, 0U) << "client " << index;
        }
    }
};

TEST(Interest, ClientsGetOnlyWhatIsInTheirZoneAndNearThem) {
    Game game;
    game.radius(50.0F);
    game.viewer(0, "city", 0.0F);
    game.viewer(1, "dungeon", 500.0F);
    game.thing("everyone", "", 0.0F, 1);
    game.thing("fountain", "city", 10.0F, 2);
    game.thing("far_house", "city", 200.0F, 3);
    game.thing("monster", "dungeon", 510.0F, 4);
    game.harness.run(80);
    EXPECT_EQ(game.seen(0, "everyone"), 1);
    EXPECT_EQ(game.seen(0, "fountain"), 2);
    EXPECT_EQ(game.seen(0, "far_house"), -1) << "beyond the radius";
    EXPECT_EQ(game.seen(0, "monster"), -1) << "another zone";
    EXPECT_EQ(game.seen(1, "everyone"), 1);
    EXPECT_EQ(game.seen(1, "fountain"), -1);
    EXPECT_EQ(game.seen(1, "monster"), 4);
}

TEST(Interest, AZoneWideThingReachesEveryViewerOfItsZoneHoweverFar) {
    Game game;
    game.radius(50.0F);
    game.viewer(0, "dungeon", 500.0F);
    game.viewer(1, "city", 0.0F);
    const Entity portal = game.thing("portal", "dungeon", 700.0F, 5);
    game.thing("far_rat", "dungeon", 700.0F, 6);
    game.server().add<engine_api::NetZoneWide>(portal);
    game.harness.run(80);
    EXPECT_EQ(game.seen(0, "portal"), 5);
    EXPECT_EQ(game.seen(0, "far_rat"), -1);
    EXPECT_EQ(game.seen(1, "portal"), -1) << "another zone never gets it";
}

TEST(Interest, AViewerThatMovesAwayLosesWhatItLeftAndGetsItBackOnReturn) {
    Game game;
    game.radius(50.0F);
    const Entity viewer = game.viewer(0, "city", 0.0F);
    game.viewer(1, "city", 0.0F);
    const Entity fountain = game.thing("fountain", "city", 10.0F, 2);
    game.harness.run(60);
    EXPECT_EQ(game.seen(0, "fountain"), 2);
    game.place(viewer, "dungeon", 500.0F);
    game.harness.run(60);
    EXPECT_EQ(game.seen(0, "fountain"), -1);
    EXPECT_EQ(game.seen(1, "fountain"), 2);
    game.server().add<Health>(fountain, Health{.points = 7});
    game.place(viewer, "city", 0.0F);
    game.harness.run(60);
    EXPECT_EQ(game.seen(0, "fountain"), 7);
    // And once more with nothing about the fountain changing meanwhile.
    game.place(viewer, "dungeon", 500.0F);
    game.harness.run(60);
    EXPECT_EQ(game.seen(0, "fountain"), -1);
    game.place(viewer, "city", 0.0F);
    game.harness.run(60);
    EXPECT_EQ(game.seen(0, "fountain"), 7);
    game.expect_no_refused_rollbacks();
}

TEST(Interest, AZonedBodyReachesOnlyItsZoneAndWithoutAViewerNothingZonedArrives) {
    Game game;
    game.viewer(0, "dungeon", 0.0F);
    const Entity crate = *game.server().spawn_named("crate");
    game.server().add<Transform>(crate, Transform{.translation = {2.0F, 0.9F, 0.0F}});
    game.server().add<engine_api::PhysicsBody>(crate, engine_api::PhysicsBody::character(0.5F, 0.4F));
    game.server().add<NetInterestZone>(crate, NetInterestZone{.zone = "dungeon"});
    game.harness.run(80);
    EXPECT_TRUE(game.client(0).find_by_name("crate").has_value());
    EXPECT_FALSE(game.client(1).find_by_name("crate").has_value()) << "client 1 has no viewer";
}

TEST(Interest, AThingAlreadyThereReachesAViewerThatAppearsLater) {
    Game game;
    game.radius(50.0F);
    game.thing("fountain", "city", 10.0F, 2);
    game.viewer(1, "city", 0.0F);
    game.harness.run(60);
    EXPECT_EQ(game.seen(0, "fountain"), -1) << "no viewer yet";
    game.viewer(0, "city", 0.0F);
    game.harness.run(60);
    EXPECT_EQ(game.seen(0, "fountain"), 2);
}

TEST(Interest, PrivateStateReachesOnlyItsClientAndFollowsAChangeOfOwner) {
    Game game(net_config(10, link(4), link(4), 5));
    game.harness.client(0).queue_input("test.add bag 3");
    game.harness.client(0).queue_input("test.add public 1");
    game.harness.run(60);
    const Entity bag = *game.server().find_by_name("bag");
    const auto owner = [&](std::size_t index) {
        game.server().add<engine_api::NetPrivateTo>(
            bag, engine_api::NetPrivateTo{.client_id = game.harness.client(index).id()});
    };
    owner(1);
    game.harness.run(120);
    EXPECT_EQ(game.seen(1, "bag"), 3);
    EXPECT_EQ(game.seen(0, "bag"), -1);
    EXPECT_EQ(game.seen(0, "public"), 1);
    game.server().add<Health>(bag, Health{.points = 9});
    game.harness.run(30);
    EXPECT_EQ(game.seen(1, "bag"), 9);
    EXPECT_EQ(game.seen(0, "bag"), -1);
    owner(0);
    game.harness.run(120);
    EXPECT_EQ(game.seen(0, "bag"), 9);
    EXPECT_EQ(game.seen(1, "bag"), -1);
    game.expect_no_refused_rollbacks();
}

// A character changes its velocity every few ticks, as an AI would: clients take the server's values and never
// rewind for it.
TEST(ServerDriven, CostsClientsNoCorrections) {
    Game game;
    const Entity monster = *game.server().spawn_named("monster");
    game.server().add<Transform>(monster, Transform{.translation = {0.0F, 5.0F, 0.0F}});
    game.server().add<engine_api::PhysicsBody>(monster, engine_api::PhysicsBody::character(0.5F, 0.4F));
    game.server().add<engine_api::NetServerDriven>(monster);
    game.server().add<Health>(monster, Health{.points = 1});
    game.harness.run(40);
    const std::vector<std::uint64_t> before{game.harness.client(0).stats().corrections,
                                            game.harness.client(1).stats().corrections};
    for (std::int32_t step = 0; step < 12; ++step) {
        const float direction = step % 2 == 0 ? 1.0F : -1.0F;
        game.server().add<engine_api::PhysicsVelocitySet>(
            monster, engine_api::PhysicsVelocitySet{.value = {direction * 3.0F, 0.0F, 0.0F}});
        game.server().add<Health>(monster, Health{.points = step});
        game.harness.run(10);
    }
    game.server().add<engine_api::PhysicsVelocitySet>(monster, engine_api::PhysicsVelocitySet{.value = {}});
    game.harness.run(40);
    const float server_x = game.server().get<Transform>(monster).translation.x;
    for (std::size_t index = 0; index < 2; ++index) {
        EXPECT_EQ(game.harness.client(index).stats().corrections, before[index]) << "client " << index;
        EXPECT_EQ(game.seen(index, "monster"), 11);
        const auto entity = game.client(index).find_by_name("monster");
        ASSERT_TRUE(entity.has_value());
        EXPECT_NEAR(game.client(index).get<Transform>(*entity).translation.x, server_x, 0.05F);
    }
    // Removed on the server, it goes on the clients, and a later correction is not refused by their old snapshots.
    game.server().add<engine_api::RemoveNetEntity>(monster);
    game.harness.run(60);
    EXPECT_FALSE(game.client(0).find_by_name("monster").has_value());
    game.thing("late", "", 0.0F, 3);
    game.harness.run(60);
    EXPECT_EQ(game.seen(0, "late"), 3);
    game.expect_no_refused_rollbacks();
}

TEST(SendBudget, ManyMovingBodiesConvergeUnderASmallBudgetWithLatencyJitterAndLoss) {
    HarnessConfig config = net_config(12, link(5, 3, 0.05F), link(5, 3, 0.05F), 21);
    config.send_budget_bytes = 200;
    Game game(config);
    for (int index = 0; index < 30; ++index) {
        game.harness.client(0).queue_input(
            std::format("physics.spawn_box box_{:02} {} 2 {} 1", index, (index % 6) * 2, (index / 6) * 2));
        game.harness.run(2);
    }
    game.harness.run(100);
    for (int index = 0; index < 30; ++index) {
        game.harness.client(1).queue_input(std::format("physics.push box_{:02} 2 3 1", index));
        game.harness.run(1);
    }
    game.harness.run(900);
    EXPECT_GT(game.harness.server().send_stats().held_back, 0U) << "the budget did hold entities back";
    EXPECT_EQ(game.harness.server().stats().refusals(), 0U);
    const std::uint64_t expected = hash(game.harness.server_app());
    EXPECT_EQ(hash(game.harness.client_app(0)), expected);
    EXPECT_EQ(hash(game.harness.client_app(1)), expected);
    game.expect_no_refused_rollbacks();
}

// Frames without a tick: a state drops a server-driven body and the next one lists it again, and a stand-in made
// from values gives way to the body.
TEST(ServerDriven, AppliesBetweenTicksFreeTheBodyNameAndReportEveryDespawn) {
    Game game;
    engine_api::World& world = game.client(0);
    BodyState body;
    body.name = "monster";
    body.description = engine_api::PhysicsBody::character(0.5F, 0.4F);
    body.synced = engine_api::Replicated::full();
    body.translation = {0.0F, 5.0F, 0.0F};
    const engine_api::NetValue value{.entity = "monster",
                                     .id = std::string(Health::net.id),
                                     .version = 1,
                                     .data = engine_api::encode_net_state(Health{.points = 1})};
    const std::set<std::string> only{"monster"};
    static_cast<void>(apply_server_driven(world, {.bodies = {}, .values = {value}}, only, Retired::KeptForRewind));
    ASSERT_TRUE(world.find_by_name("monster").has_value());
    const ReplicatedState whole{.bodies = {body}, .values = {value}};
    EXPECT_EQ(apply_server_driven(world, whole, only, Retired::KeptForRewind).size(), 1U)
        << "the stand-in gave way to the body";
    EXPECT_EQ(apply_server_driven(world, {}, only, Retired::KeptForRewind).size(), 1U) << "the body left the state";
    EXPECT_FALSE(world.find_by_name("monster").has_value());
    static_cast<void>(apply_server_driven(world, whole, only, Retired::KeptForRewind));
    const auto again = world.find_by_name("monster");
    ASSERT_TRUE(again.has_value());
    EXPECT_TRUE(world.has<engine_physics_app::PhysicsLink>(*again)) << "the old body's name is free";
}

// The grid only chooses candidates: every answer equals testing every entity with the rule.
TEST(InterestGrid, AnswersEveryClientAsThePerEntityRuleDoes) {
    retreat::coresdk_rng::RetreatRng rng = retreat::coresdk_rng::RetreatRng::from_seed(4);
    const std::vector<std::string> zones{"town", "mine"};
    const auto coordinate = [&rng] { return (static_cast<float>(rng.next_u64() % 2001ULL) - 1000.0F) * 0.1F; };
    for (int scene = 0; scene < 300; ++scene) {
        std::optional<float> radius;
        if (scene % 5 != 0) {
            radius = static_cast<float>(rng.next_u64() % 40ULL);
        }
        std::vector<InterestEntity> entities;
        for (int index = 0; index < 40; ++index) {
            InterestEntity entity;
            if (rng.next_u64() % 8ULL == 0) {
                entity.private_to = static_cast<std::uint32_t>(rng.next_u64() % 3ULL);
            }
            if (rng.next_u64() % 6ULL != 0) {
                entity.zoned = ZonedPlace{
                    .at = {.zone = zones[rng.next_u64() % 2ULL], .position = {coordinate(), 0.0F, coordinate()}},
                    .zone_wide = rng.next_u64() % 10ULL == 0};
            }
            entities.push_back(entity);
        }
        const InterestGrid grid(entities, radius);
        for (std::uint32_t client = 0; client < 3; ++client) {
            std::optional<engine_api::ZonePosition> viewer;
            if (client != 2 || scene % 2 == 0) {
                viewer = engine_api::ZonePosition{.zone = zones[rng.next_u64() % 2ULL],
                                                  .position = {coordinate(), 0.0F, coordinate()}};
            }
            const auto was_seen = [](std::size_t index) { return index % 3 == 0; };
            const InterestAudience got = grid.audience(client, viewer, was_seen);
            for (std::size_t index = 0; index < entities.size(); ++index) {
                const InterestEntity& entity = entities[index];
                bool expected = !entity.private_to.has_value() || *entity.private_to == client;
                if (expected && entity.zoned.has_value()) {
                    expected = engine_api::is_interesting(
                        entity.zoned->at, viewer, entity.zoned->zone_wide ? std::nullopt : radius, was_seen(index));
                }
                ASSERT_EQ(got.visible[index], expected) << "scene " << scene << " entity " << index;
            }
        }
    }
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
