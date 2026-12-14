// Lag compensation: a client's shot at what it sees hits on the server, because the server casts against where the
// target was at the client's view tick (port of net_lag.rs).
#include <gtest/gtest.h>

#include <format>
#include <memory>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/lag_compensation.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/visuals.hpp"
#include "retreat_engine_core/view_install.hpp"
#include "retreat_engine_netcore/harness.hpp"
#include "retreat_engine_physics_app/pose_history.hpp"

namespace retreat::engine_netcore::testing {
namespace {

// Fast enough that the target moves several body widths during the lag.
constexpr float target_speed = 8.0F;

// What the shots of this world hit, in order (synced, so client and server can be compared).
struct Shots {
    std::string hits;
    static constexpr engine_api::NetStateInfo net{.id = "test.shots"};
    static void net_fields(auto& self, auto&& field) {
        field("hits", self.hits);
    }
};

// Marks the body that runs along +x.
struct Runner {};

// `test.shoot <x> <view_tick>`: a ray along -z at `x`.
engine_api::CommandResult shoot_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto x = args.parse<float>(0, "x");
    const auto view_tick = args.parse<double>(1, "view_tick");
    if (!x || !view_tick) {
        return std::unexpected(!x ? x.error() : view_tick.error());
    }
    const auto hit = engine_api::cast_ray_at(
        world, {.origin = {*x, 1.0F, 10.0F}, .direction = {0.0F, 0.0F, -1.0F}, .max_distance = 20.0F}, *view_tick);
    const std::string name = hit ? hit->name : "nothing";
    world.for_each_named_in_name_order<Shots>(
        [&](engine_api::Entity, Shots& shots) { shots.hits += (shots.hits.empty() ? "" : ",") + name; });
    return engine_api::CommandOutcome::proceed();
}

void run_runners(engine_api::World& world) {
    for (const engine_api::Entity entity : world.holders_of<Runner>()) {
        world.add<engine_api::PhysicsVelocitySet>(entity, engine_api::PhysicsVelocitySet{{target_speed, 0.0F, 0.0F}});
    }
}

void add_lag_game(engine_api::App& app) {
    engine_core::install_view(app);
    engine_api::register_net_state<Shots>(app.world());
    engine_api::register_command(app, "test.shoot", "test.shoot <x> <view_tick>", &shoot_command);
    app.add_system(engine_api::Schedule::FixedUpdate,
                   engine_api::system_desc("test.run_runners", &run_runners, {}, {},
                                           {std::string(engine_api::physics_control_set)}));
}

// A running target above the ground and the shot record, both on the server.
std::unique_ptr<NetHarness> lag_harness() {
    const engine_net::LinkConditions conditions{.latency_ticks = 8, .jitter_ticks = 1, .loss = 0.0F};
    HarnessConfig config;
    config.margin_ticks = 4;
    config.up = conditions;
    config.down = conditions;
    config.seed = 17;
    config.allowed_commands = {"test.shoot"};
    auto harness = std::make_unique<NetHarness>(config, 1, &add_lag_game);
    static_cast<void>(harness->run_until_joined(600));
    engine_api::World& server = harness->server_app().world();
    server.add<Shots>(*server.spawn_named("shots"));
    const engine_api::Entity runner = *server.spawn_named("runner");
    server.add<engine_api::Transform>(runner, engine_api::Transform{.translation = {-20.0F, 1.0F, 0.0F}});
    server.add<engine_api::PhysicsBody>(runner, engine_api::PhysicsBody::character(0.5F, 0.4F));
    server.add<Runner>(runner);
    harness->run(200);
    return harness;
}

std::string shots(engine_api::App& app) {
    const auto entity = app.world().find_by_name("shots");
    return entity ? app.world().get<const Shots>(*entity).hits : "no record";
}

struct Seen {
    double view = 0.0;
    float x = 0.0F;
};

// What the client sees: its view tick and where the target is drawn at it.
Seen client_view(NetHarness& harness) {
    engine_api::World& client = harness.client_app(0).world();
    const auto view = client.resource<engine_api::NetViewTick>().view;
    EXPECT_TRUE(view.has_value());
    const auto past = client.resource<engine_physics_app::PoseHistory>().at(view.value_or(0.0));
    const auto runner = past.find("runner");
    EXPECT_NE(runner, past.end());
    return {.view = view.value_or(0.0), .x = runner == past.end() ? 0.0F : runner->second.translation.x};
}

void shoot(NetHarness& harness, float x, double view) {
    harness.client(0).queue_input(std::format("test.shoot {} {}", x, view));
    harness.run(101);
}

TEST(Lag, AShotAtWhatTheClientSeesHitsOnlyWithItsViewTick) {
    auto harness = lag_harness();
    const Seen seen = client_view(*harness);
    EXPECT_LT(seen.view, static_cast<double>(harness->server().tick()));
    shoot(*harness, seen.x, seen.view);
    EXPECT_EQ(shots(harness->server_app()), "runner");
    // The client predicted the same result.
    EXPECT_EQ(shots(harness->client_app(0)), "runner");

    const Seen later = client_view(*harness);
    shoot(*harness, later.x, 0.0);
    EXPECT_EQ(shots(harness->server_app()), "runner,nothing") << "without the view tick the target has moved on";
}

TEST(Lag, TheServerRewindsNoFurtherThanItsHistory) {
    auto harness = lag_harness();
    const auto& history = harness->server_app().world().resource<engine_physics_app::PoseHistory>();
    ASSERT_TRUE(history.newest().has_value());
    const auto newest = history.newest().value_or(0);
    const auto x_at = [&](double view) { return history.at(view).at("runner").translation.x; };
    const float at_oldest = x_at(static_cast<double>(newest - engine_api::max_rewind_ticks));
    EXPECT_EQ(x_at(1.0), at_oldest);
    EXPECT_GT(x_at(static_cast<double>(newest)) - at_oldest, 7.5F);
}

TEST(Lag, ATargetRemovedAfterTheViewTickCanStillBeHit) {
    auto harness = lag_harness();
    const Seen seen = client_view(*harness);
    engine_api::World& server = harness->server_app().world();
    server.add<engine_api::RemovePhysicsBody>(*server.find_by_name("runner"));
    shoot(*harness, seen.x, seen.view);
    EXPECT_EQ(shots(harness->server_app()), "runner");
}

TEST(Lag, ARemoteInterpolatedEntityIsDrawnWhereTheServerWillLook) {
    auto harness = lag_harness();
    engine_api::App& app = harness->client_app(0);
    engine_api::World& client = app.world();
    const engine_api::Entity runner = *client.find_by_name("runner");
    client.add<engine_api::RemoteInterpolation>(runner);
    client.add<engine_api::DrawnPose>(runner);
    harness->run(2);
    const Seen seen = client_view(*harness);
    app.run_schedule(engine_api::Schedule::Update);
    app.run_schedule(engine_api::Schedule::PostUpdate);
    const float drawn = client.get<const engine_api::DrawnPose>(runner).translation.x;
    EXPECT_NEAR(drawn, seen.x, 1.0e-4F);
    EXPECT_EQ(client.get<const engine_api::GlobalTransform>(runner).translation.x, drawn);
    // The simulation is ahead.
    EXPECT_GT(client.get<const engine_api::Transform>(runner).translation.x, drawn + 1.0F);
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
