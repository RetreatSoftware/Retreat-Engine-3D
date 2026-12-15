// Stairs, teleports, render smoothing and characters over the network (the networked cases of net_motion.rs and
// net_character.rs; the single-machine ones are stepping_test.cpp and rollback_test.cpp of the physics app).
#include <gtest/gtest.h>

#include <cmath>
#include <format>
#include <memory>
#include <string>

#include "mover_game.hpp"
#include "retreat_engine_api/analog_input.hpp"
#include "retreat_engine_api/character_motion.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_input/input.hpp"

namespace retreat::engine_netcore::testing {
namespace {

constexpr float half_height = 0.5F;
constexpr float radius = 0.4F;
// Height of a standing character's center above the floor.
constexpr float standing = half_height + radius;
constexpr float gravity = 19.6F;

// The velocity a test character wants.
struct Walk {
    float x = 0.0F;
    bool jump = false;
    static constexpr engine_api::NetStateInfo net{.id = "test.walk"};
    static void net_fields(auto& self, auto&& field) {
        field("x", self.x);
        field("jump", self.jump);
    }
};

// `test.walk <name> <x> <jump 0|1>`.
engine_api::CommandResult walk_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto name = args.parse<std::string>(0, "name");
    const auto x = args.parse<float>(1, "x");
    const auto jump = args.parse<std::uint32_t>(2, "jump");
    if (!name || !x || !jump) {
        return std::unexpected(!name ? name.error() : (!x ? x.error() : jump.error()));
    }
    world.for_each_named_in_name_order<Walk>([&](engine_api::Entity entity, Walk& walk) {
        if (world.name_of(entity) == *name) {
            walk = {.x = *x, .jump = *jump != 0};
        }
    });
    return engine_api::CommandOutcome::proceed();
}

void control(engine_api::World& world) {
    const float step = world.resource<const engine_api::FixedTime>().timestep_seconds();
    world.for_each_named_in_name_order<const Walk>([&](engine_api::Entity entity, const Walk& walk) {
        const auto* ground = world.try_get<const engine_api::CharacterGround>(entity);
        const auto* velocity = world.try_get<const engine_api::PhysicsVelocity>(entity);
        if (ground == nullptr || velocity == nullptr) {
            return;
        }
        float vertical = velocity->linear.y - (gravity * step);
        if (ground->grounded) {
            vertical = walk.jump ? 7.0F : 0.0F;
        }
        world.add<engine_api::PhysicsVelocitySet>(entity, engine_api::PhysicsVelocitySet{{walk.x, vertical, 0.0F}});
    });
}

// Five steps of 0.2 up to a platform 1 high from x 2.
void add_stairs_game(engine_api::App& app) {
    engine_core::install_view(app);
    engine_api::World& world = app.world();
    const engine_api::Entity floor = *world.spawn_named("floor");
    world.add<engine_api::Transform>(floor, engine_api::Transform{.translation = {0.0F, -0.5F, 0.0F}});
    world.add<engine_api::PhysicsBody>(
        floor, engine_api::PhysicsBody{.kind = engine_api::PhysicsBodyKind::Fixed,
                                       .shape = engine_api::PhysicsShape::cuboid({40.0F, 0.5F, 4.0F})});
    for (int step = 0; step < 5; ++step) {
        const float start = 2.0F + (0.5F * static_cast<float>(step));
        const float end = step == 4 ? 12.0F : start + 0.5F;
        const float top = 0.2F * static_cast<float>(step + 1);
        const engine_api::Entity block = *world.spawn_named(std::format("step_{}", step));
        world.add<engine_api::Transform>(
            block, engine_api::Transform{.translation = {(start + end) / 2.0F, top / 2.0F, 0.0F}});
        world.add<engine_api::PhysicsBody>(
            block, engine_api::PhysicsBody{
                       .kind = engine_api::PhysicsBodyKind::Fixed,
                       .shape = engine_api::PhysicsShape::cuboid({(end - start) / 2.0F, top / 2.0F, 4.0F})});
    }
    engine_api::register_net_state<Walk>(world);
    engine_api::register_command(app, "test.walk", "test.walk <name> <x> <jump>", &walk_command);
    app.add_system(
        engine_api::Schedule::FixedUpdate,
        engine_api::system_desc("test.control", &control, {}, {}, {std::string(engine_api::physics_control_set)}));
}

engine_net::LinkConditions conditions_of(std::uint32_t latency, std::uint32_t jitter, float loss) {
    return {.latency_ticks = latency, .jitter_ticks = jitter, .loss = loss};
}

// Two clients and a character the server spawned in front of a staircase.
std::unique_ptr<NetHarness> stairs_harness(std::int64_t margin, engine_net::LinkConditions conditions) {
    HarnessConfig config;
    config.margin_ticks = margin;
    config.up = conditions;
    config.down = conditions;
    config.seed = 4;
    config.allowed_commands = {"test.walk"};
    auto harness = std::make_unique<NetHarness>(config, 2, &add_stairs_game);
    EXPECT_TRUE(harness->run_until_joined(600));
    engine_api::World& server = harness->server_app().world();
    const engine_api::Entity hero = *server.spawn_named("hero");
    server.add<engine_api::Transform>(hero, engine_api::Transform{.translation = {0.0F, standing + 0.01F, 0.0F}});
    server.add<engine_api::PhysicsBody>(hero, engine_api::PhysicsBody::character(half_height, radius));
    server.add<Walk>(hero);
    server.add<engine_api::CharacterStepping>(
        hero, engine_api::CharacterStepping{.max_step_height = 0.3F, .max_slope_degrees = 45.0F});
    harness->run(120);
    return harness;
}

coresdk_math::Vec3 position(engine_api::App& app, const std::string& name) {
    const auto entity = app.world().find_by_name(name);
    EXPECT_TRUE(entity.has_value()) << "no " << name;
    return entity ? app.world().get<const engine_api::Transform>(*entity).translation : coresdk_math::Vec3{};
}

void send(NetHarness& harness, const std::string& line) {
    harness.client(0).queue_input(line);
    harness.step();
}

void teleport(NetHarness& harness, coresdk_math::Vec3 to) {
    engine_api::World& server = harness.server_app().world();
    server.add<engine_api::PhysicsTeleport>(*server.find_by_name("hero"), engine_api::PhysicsTeleport{to});
}

void expect_all_at_the_same_place(NetHarness& harness) {
    const coresdk_math::Vec3 server = position(harness.server_app(), "hero");
    for (std::size_t index = 0; index < 2; ++index) {
        EXPECT_LT(coresdk_math::length(position(harness.client_app(index), "hero") - server), 2.0e-3F)
            << "client " << index;
        EXPECT_EQ(harness.client(index).stats().refused_rollbacks, 0U);
    }
}

TEST(Motion, StairsArePredictedWithoutCorrections) {
    auto harness = stairs_harness(10, conditions_of(5, 0, 0.0F));
    send(*harness, "test.walk hero 4 0");
    const auto before = harness->client(0).stats().corrections;
    harness->run(110);
    EXPECT_EQ(harness->client(0).stats().corrections, before);
    send(*harness, "test.walk hero 0 0");
    harness->run(200);
    EXPECT_GT(position(harness->server_app(), "hero").y, 1.5F);
    expect_all_at_the_same_place(*harness);
}

TEST(Motion, AServerTeleportReachesLaggingClientsAndStairsConvergeWithLoss) {
    auto harness = stairs_harness(6, conditions_of(6, 3, 0.15F));
    send(*harness, "test.walk hero 4 0");
    harness->run(60);
    teleport(*harness, {-6.0F, standing, 0.0F});
    harness->run(200);
    send(*harness, "test.walk hero 0 0");
    harness->run(300);
    const coresdk_math::Vec3 after = position(harness->server_app(), "hero");
    EXPECT_GT(after.x, -6.0F);
    expect_all_at_the_same_place(*harness);
}

// Draws one frame worth `seconds` of virtual time.
float draw(engine_api::App& app, double seconds) {
    app.world().resource<engine_api::VirtualTime>().advance(static_cast<engine_api::DurationNs>(seconds * 1.0e9));
    app.run_schedule(engine_api::Schedule::Update);
    app.run_schedule(engine_api::Schedule::PostUpdate);
    return app.world().get<const engine_api::GlobalTransform>(*app.world().find_by_name("hero")).translation.x;
}

TEST(Motion, ACorrectionIsDrawnSmoothlyWhileTheSimulationIsExact) {
    auto harness = stairs_harness(8, conditions_of(4, 0, 0.0F));
    engine_api::App& app = harness->client_app(1);
    const engine_api::Entity hero = *app.world().find_by_name("hero");
    app.world().add<engine_api::RenderSmoothing>(hero,
                                                 engine_api::RenderSmoothing{.half_life = 0.1F, .snap_distance = 2.0F});
    app.world().add<engine_api::DrawnPose>(hero);
    harness->run(10);
    const float before = draw(app, 0.001);
    teleport(*harness, {-1.0F, standing, 0.0F});
    const auto corrections = harness->client(1).stats().corrections;
    for (int tick = 0; tick < 200 && harness->client(1).stats().corrections == corrections; ++tick) {
        harness->step();
    }
    const float simulated = position(app, "hero").x;
    EXPECT_NEAR(simulated, -1.0F, 0.01F);
    EXPECT_NEAR(draw(app, 0.001), before, 0.05F) << "no snap";
    EXPECT_EQ(position(app, "hero").x, simulated) << "drawing does not touch the simulation";
    EXPECT_NEAR(draw(app, 0.1), -0.5F, 0.05F) << "half way";
    EXPECT_NEAR(draw(app, 2.0), simulated, 0.001F);
}

void run_line(NetHarness& harness, std::size_t client, const std::string& line) {
    const auto result = engine_api::run_command_line(harness.client_app(client).world(), line);
    ASSERT_TRUE(result.has_value()) << result.error().message;
}

void expect_movers_converged(NetHarness& harness) {
    for (const char* name : {"mover_0", "mover_1"}) {
        const coresdk_math::Vec3 server = position(harness.server_app(), name);
        for (std::size_t index = 0; index < 2; ++index) {
            EXPECT_LT(coresdk_math::length(position(harness.client_app(index), name) - server), 2.0e-3F)
                << "client " << index << " " << name;
            EXPECT_EQ(harness.client(index).stats().refused_rollbacks, 0U);
        }
    }
}

TEST(Motion, WithEnoughLeadACharacterIsPredictedWithoutCorrections) {
    auto harness = mover_harness(10, conditions_of(5, 0, 0.0F));
    // Client 1 only learns what client 0 does from the server, so judge a game with one player.
    run_line(*harness, 0, "test.axis 1");
    harness->run(40);
    const auto before = harness->client(0).stats().corrections;
    harness->run(200);
    EXPECT_EQ(harness->server().late_inputs(), 0U);
    EXPECT_EQ(harness->client(0).stats().corrections, before);
}

TEST(Motion, LagJitterAndLossAreCorrectedAndConverge) {
    auto harness = mover_harness(3, conditions_of(6, 3, 0.15F));
    run_line(*harness, 0, "test.axis 1");
    run_line(*harness, 1, "test.axis -1");
    harness->run(220);
    run_line(*harness, 0, "test.axis 0");
    run_line(*harness, 1, "test.axis 0");
    harness->run(200);
    EXPECT_GT(harness->client(0).stats().corrections, 0U);
    expect_movers_converged(*harness);
    const auto settled = harness->client(0).stats().corrections;
    harness->run(100);
    EXPECT_EQ(harness->client(0).stats().corrections, settled);
}

// Mouse movement read once per live tick: a replay must not swallow it.
struct Aim {
    float yaw = 0.0F;
};

struct Turned {
    float yaw = 0.0F;
    static constexpr engine_api::NetStateInfo net{.id = "test.turned"};
    static void net_fields(auto& self, auto&& field) {
        field("yaw", self.yaw);
    }
};

engine_api::CommandResult turn_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto yaw = args.parse<float>(0, "yaw");
    if (!yaw) {
        return std::unexpected(yaw.error());
    }
    world.for_each_named_in_name_order<Turned>([&](engine_api::Entity, Turned& turned) { turned.yaw = *yaw; });
    return engine_api::CommandOutcome::proceed();
}

void send_look(engine_api::World& world) {
    auto& aim = world.resource<Aim>();
    aim.yaw += world.resource<engine_api::AnalogInput>().look().x * 0.01F;
    // Client 0 only: it is the one that turns.
    if (world.resource<engine_api::NetLocalClient>().client_id == 0U) {
        world.resource<engine_api::NetInputQueue>().push(std::format("test.turn {}", aim.yaw));
    }
}

void add_look_game(engine_api::App& app) {
    add_mover_game(app);
    engine_input::install_input(app);
    app.world().init_resource<Aim>();
    engine_api::register_net_state<Turned>(app.world());
    engine_api::register_command(app, "test.turn", "test.turn <yaw>", &turn_command);
    app.add_system(engine_api::Schedule::FixedUpdate,
                   engine_api::system_desc("test.send_look", &send_look, {std::string(engine_api::input_actions_set)}));
}

TEST(Motion, AReplayDoesNotSwallowPendingMouseMovement) {
    HarnessConfig config = mover_config(10, conditions_of(5, 0, 0.0F), 21);
    config.allowed_commands.emplace_back("test.turn");
    NetHarness harness(config, 2, &add_look_game);
    ASSERT_TRUE(harness.run_until_joined(600));
    engine_api::World& server = harness.server_app().world();
    spawn_mover(server, "mover_1", 1, 0.0F, 3.0F);
    server.add<Turned>(*server.spawn_named("turned"));
    harness.run(120);
    // A server-only move forces a correction while client 0 has movement pending.
    for (int step = 0; step < 30; ++step) {
        if (step % 10 == 0) {
            const engine_api::Entity other = *server.find_by_name("mover_1");
            server.add<engine_api::PhysicsVelocitySet>(other, engine_api::PhysicsVelocitySet{{0.0F, 3.0F, 0.0F}});
            server.get<Mover>(other).move_x = 0.5F;
        }
        run_line(harness, 0, "input.look 1 0");
        harness.step();
    }
    harness.run(100);
    EXPECT_GT(harness.client(0).stats().corrections, 0U);
    EXPECT_NEAR(server.get<const Turned>(*server.find_by_name("turned")).yaw, 0.30F, 1.0e-4F)
        << "every count of movement arrived once";
}

TEST(Motion, RenderSmoothingDefaultsMatchTheRustContract) {
    const engine_api::RenderSmoothing smoothing;
    EXPECT_EQ(smoothing.half_life, 0.08F);
    EXPECT_EQ(smoothing.snap_distance, 2.0F);
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
