// What a client shows frame by frame, with frame times that differ from the tick: another player must move evenly
// on screen while corrections happen all the time (port of net_frames.rs).
#include <gtest/gtest.h>

#include <array>
#include <format>
#include <memory>
#include <string>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/view_install.hpp"
#include "retreat_engine_netcore/harness.hpp"
#include "retreat_engine_physics_app/snapshot.hpp"

namespace retreat::engine_netcore::testing {
namespace {

constexpr float speed = 4.0F;
// Radians the walker turns per tick of input: its heading changes with every input.
constexpr float turn = 0.02F;

// The way the walker is heading: synced, set by its player's input.
struct Heading {
    float yaw = 0.0F;
    static constexpr engine_api::NetStateInfo net{.id = "test.heading"};
    static void net_fields(auto& self, auto&& field) {
        field("yaw", self.yaw);
    }
};

// Client 0 turns steadily.
struct Turning {
    float yaw = 0.0F;
};

// `test.head <yaw>`.
engine_api::CommandResult head_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto yaw = args.parse<float>(0, "yaw");
    if (!yaw) {
        return std::unexpected(yaw.error());
    }
    world.for_each_named_in_name_order<Heading>([&](engine_api::Entity entity, Heading& heading) {
        if (world.name_of(entity) == "turner") {
            heading.yaw = *yaw;
        }
    });
    return engine_api::CommandOutcome::proceed();
}

void steer_and_walk(engine_api::World& world) {
    if (world.resource<engine_api::NetLocalClient>().client_id == 0U) {
        auto& turning = world.resource<Turning>();
        turning.yaw += turn;
        world.resource<engine_api::NetInputQueue>().push(std::format("test.head {}", turning.yaw));
    }
    world.for_each_named_in_name_order<const Heading>([&](engine_api::Entity entity, const Heading& heading) {
        const auto way = coresdk_math::rotate(coresdk_math::quat_from_axis_angle({0.0F, 1.0F, 0.0F}, heading.yaw),
                                              {speed, 0.0F, 0.0F});
        world.add<engine_api::PhysicsVelocitySet>(entity, engine_api::PhysicsVelocitySet{way});
    });
}

void add_frame_game(engine_api::App& app) {
    engine_core::install_view(app);
    app.world().init_resource<Turning>();
    engine_api::register_net_state<Heading>(app.world());
    engine_api::register_command(app, "test.head", "test.head <yaw>", &head_command);
    app.add_system(engine_api::Schedule::FixedUpdate,
                   engine_api::system_desc("test.steer_and_walk", &steer_and_walk, {}, {},
                                           {std::string(engine_api::physics_control_set)}));
}

TEST(Frames, ARestoreKeepsTheTimeAccumulatedTowardsTheNextTick) {
    const HarnessConfig config;
    NetHarness harness(config, 1, &add_frame_game);
    engine_api::World& world = harness.client_app(0).world();
    const auto snapshot = engine_physics_app::capture_physics(world);
    auto& time = world.resource<engine_api::FixedTime>();
    time.set_overstep_ns(9'000'000);
    ASSERT_TRUE(engine_physics_app::restore_physics(world, snapshot).has_value());
    EXPECT_EQ(world.resource<engine_api::FixedTime>().overstep_ns(), 9'000'000);
}

TEST(Frames, WhileAPlayerKeepsTurningBothWalkersMoveEvenlyOnTheOtherScreen) {
    // 75 frames per second against 64 ticks (60 and 144 are not tested: CLAUDE.md, "Rules without a fast test").
    for (const engine_api::DurationNs frame_ns : {13'333'000LL}) {
        const engine_net::LinkConditions conditions{.latency_ticks = 3, .jitter_ticks = 1, .loss = 0.0F};
        HarnessConfig config;
        config.margin_ticks = 6;
        config.up = conditions;
        config.down = conditions;
        config.seed = 9;
        config.allowed_commands = {"test.head"};
        NetHarness harness(config, 2, &add_frame_game);
        engine_api::World& server = harness.server_app().world();
        // `turner` is client 0's; `own` walks straight and stands for the observer's character.
        for (const auto& [name, x] : {std::pair{"turner", 0.0F}, std::pair{"own", -8.0F}}) {
            const engine_api::Entity walker = *server.spawn_named(name);
            server.add<engine_api::Transform>(walker, engine_api::Transform{.translation = {x, 0.9F, 0.0F}});
            server.add<engine_api::PhysicsBody>(walker, engine_api::PhysicsBody::character(0.5F, 0.4F));
            server.add<Heading>(walker);
        }
        // Join and settle.
        harness.run_frames(frame_ns, 45, [](std::uint64_t) {});
        engine_api::World& observer = harness.client_app(1).world();
        const auto turner = observer.find_by_name("turner");
        const auto own = observer.find_by_name("own");
        ASSERT_TRUE(turner.has_value() && own.has_value());
        // As a character module dresses them: the other player from the server's past, the own one smoothed
        // between ticks.
        observer.add<engine_api::RemoteInterpolation>(*turner);
        observer.add<engine_api::DrawnPose>(*turner);
        observer.add<engine_api::RenderSmoothing>(*own);
        observer.add<engine_api::DrawnPose>(*own);
        harness.run_frames(frame_ns, 10, [](std::uint64_t) {});
        const std::uint64_t corrections = harness.client(1).stats().corrections;
        std::array<std::vector<coresdk_math::Vec3>, 2> drawn;
        harness.run_frames(frame_ns, 45, [&](std::uint64_t) {
            drawn[0].push_back(observer.get<const engine_api::GlobalTransform>(*turner).translation);
            drawn[1].push_back(observer.get<const engine_api::GlobalTransform>(*own).translation);
        });
        EXPECT_GT(harness.client(1).stats().corrections - corrections, 4U);
        const float expected = speed * static_cast<float>(frame_ns) / 1.0e9F;
        for (std::size_t who = 0; who < 2; ++who) {
            std::string uneven;
            for (std::size_t index = 1; index < drawn.at(who).size(); ++index) {
                const float ratio = coresdk_math::length(drawn.at(who)[index] - drawn.at(who)[index - 1]) / expected;
                if (ratio < 0.75F || ratio > 1.25F) {
                    uneven += std::format(" {}:{:.2f}", index, ratio);
                }
            }
            EXPECT_EQ(uneven, "") << (who == 0 ? "the other player" : "the own character") << ", frame " << frame_ns;
        }
    }
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
