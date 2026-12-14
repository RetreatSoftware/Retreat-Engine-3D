// How long another player takes to see what a player does: from the first frame the actor draws its walker moving
// to the first frame an observer draws it moving, on a localhost-like link, after the things that disturb a real
// session (a slow join, a frozen window on either side, a late joiner). The bound is local_latency_budget_ms; the
// delay must also return to it (port of net_latency.rs).
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/view_install.hpp"
#include "retreat_engine_netcore/harness.hpp"
#include "retreat_engine_netcore/tick_pacing.hpp"

namespace retreat::engine_netcore::testing {
namespace {

// 75 frames per second.
constexpr engine_api::DurationNs frame_ns = 13'333'000;
constexpr std::uint64_t second = 75;

// The speed the walker was told to walk at: synced, set by its player's input.
struct Go {
    float speed = 0.0F;
    static constexpr engine_api::NetStateInfo net{.id = "test.go"};
    static void net_fields(auto& self, auto&& field) {
        field("speed", self.speed);
    }
};

// `test.go <speed>`.
engine_api::CommandResult go_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto speed = args.parse<float>(0, "speed");
    if (!speed) {
        return std::unexpected(speed.error());
    }
    world.for_each_named_in_name_order<Go>([&](engine_api::Entity, Go& go) { go.speed = *speed; });
    return engine_api::CommandOutcome::proceed();
}

void walk(engine_api::World& world) {
    world.for_each_named_in_name_order<const Go>([&](engine_api::Entity entity, const Go& go) {
        world.add<engine_api::PhysicsVelocitySet>(entity, engine_api::PhysicsVelocitySet{{go.speed, 0.0F, 0.0F}});
    });
}

void add_latency_game(engine_api::App& app) {
    engine_core::install_view(app);
    engine_api::register_net_state<Go>(app.world());
    engine_api::register_command(app, "test.go", "test.go <speed>", &go_command);
    app.add_system(engine_api::Schedule::FixedUpdate,
                   engine_api::system_desc("test.walk", &walk, {}, {}, {std::string(engine_api::physics_control_set)}));
}

// A server, the actor (client 0) and the observer (client 1) as two windows on one machine.
std::unique_ptr<NetHarness> session() {
    HarnessConfig config;
    // What a real client uses.
    config.margin_ticks = 6;
    config.seed = 4;
    config.allowed_commands = {"test.go"};
    auto harness = std::make_unique<NetHarness>(config, 2, &add_latency_game);
    engine_api::World& server = harness->server_app().world();
    const engine_api::Entity runner = *server.spawn_named("runner");
    server.add<engine_api::Transform>(runner, engine_api::Transform{.translation = {0.0F, 0.9F, 0.0F}});
    server.add<engine_api::PhysicsBody>(runner, engine_api::PhysicsBody::character(0.5F, 0.4F));
    server.add<Go>(runner);
    return harness;
}

void run(NetHarness& harness, std::uint64_t seconds) {
    harness.run_frames(frame_ns, seconds * second, [](std::uint64_t) {});
}

engine_api::Entity runner_of(NetHarness& harness, std::size_t client) {
    const auto found = harness.client_app(client).world().find_by_name("runner");
    EXPECT_TRUE(found.has_value()) << "the runner is replicated";
    return found ? *found : engine_api::Entity{};
}

float drawn(NetHarness& harness, std::size_t client, engine_api::Entity entity) {
    return harness.client_app(client).world().get<const engine_api::GlobalTransform>(entity).translation.x;
}

template <class Component>
void ensure(engine_api::World& world, engine_api::Entity entity) {
    if (!world.has<Component>(entity)) {
        world.add<Component>(entity);
    }
    if (!world.has<engine_api::DrawnPose>(entity)) {
        world.add<engine_api::DrawnPose>(entity);
    }
}

// The actor starts walking; returns how long after the actor's screen the observer's shows it, in milliseconds.
// The walker stops again and both settle.
double seen_after(NetHarness& harness) {
    const std::array<engine_api::Entity, 2> walkers{runner_of(harness, 0), runner_of(harness, 1)};
    ensure<engine_api::RenderSmoothing>(harness.client_app(0).world(), walkers[0]);
    ensure<engine_api::RemoteInterpolation>(harness.client_app(1).world(), walkers[1]);
    run(harness, 1);
    const std::array<float, 2> start{drawn(harness, 0, walkers[0]), drawn(harness, 1, walkers[1])};
    harness.client(0).queue_input("test.go 3");
    std::array<std::optional<std::uint64_t>, 2> moved;
    harness.run_frames(frame_ns, 4 * second, [&](std::uint64_t frame) {
        for (std::size_t who = 0; who < 2; ++who) {
            if (!moved.at(who) && std::fabs(drawn(harness, who, walkers.at(who)) - start.at(who)) > 0.004F) {
                moved.at(who) = frame;
            }
        }
    });
    harness.client(0).queue_input("test.go 0");
    run(harness, 1);
    EXPECT_TRUE(moved[0].has_value()) << "the actor sees itself move";
    EXPECT_TRUE(moved[1].has_value()) << "the observer sees the actor move within 4 s";
    const std::uint64_t own = moved[0].value_or(0);
    const std::uint64_t seen = moved[1].value_or(4 * second);
    return static_cast<double>(seen > own ? seen - own : 0) * static_cast<double>(frame_ns) / 1.0e6;
}

// The delay is within the budget, and so is what the actor's inputs wait in the server.
void expect_within_budget(NetHarness& harness, const std::string& when) {
    const auto wait = harness.client(0).stats().input_wait_ticks;
    ASSERT_TRUE(wait.has_value()) << when;
    EXPECT_LE(*wait, target_slack_ticks + drain_deadband_ticks + 1)
        << when << ": the actor's inputs wait in the server";
    for (int attempt = 0; attempt < 3; ++attempt) {
        EXPECT_LE(seen_after(harness), static_cast<double>(local_latency_budget_ms))
            << when << ", walk " << attempt << ": the observer sees the walk late";
    }
}

TEST(Latency, AnotherPlayerSeesAnActionWithinTheBudgetAndKeepsDoingSo) {
    auto harness = session();
    run(*harness, 6);
    expect_within_budget(*harness, "after joining");
    run(*harness, 60);
    expect_within_budget(*harness, "a minute later");
}

TEST(Latency, AJoinDuringSlowFirstFramesDoesNotLeaveADelay) {
    auto harness = session();
    // The actor's window stalls between its hello and the answer: the measured round trip, and so its starting
    // lead, are far too large.
    run(*harness, 0);
    harness->run_frames(frame_ns, 1, [](std::uint64_t) {});
    for (int stall = 0; stall < 4; ++stall) {
        harness->set_client_frozen(0, true);
        harness->run_frames(frame_ns, second / 2, [](std::uint64_t) {});
        harness->set_client_frozen(0, false);
        harness->run_frames(frame_ns, 1, [](std::uint64_t) {});
    }
    run(*harness, 6);
    expect_within_budget(*harness, "after a stalling join");
}

TEST(Latency, TheDelayRecoversAfterEitherWindowFreezesAndAfterALateJoin) {
    auto harness = session();
    // The observer joins ten seconds after the actor.
    harness->set_client_frozen(1, true);
    run(*harness, 10);
    harness->set_client_frozen(1, false);
    run(*harness, 6);
    expect_within_budget(*harness, "after a late join");
    for (std::size_t client = 0; client < 2; ++client) {
        // A short stall, a dragged window, and one long enough to lose simulated time.
        for (const std::uint64_t seconds : {1ULL, 3ULL}) {
            harness->set_client_frozen(client, true);
            run(*harness, seconds);
            harness->set_client_frozen(client, false);
            run(*harness, 8);
            expect_within_budget(*harness, std::format("after client {} froze {} s", client, seconds));
        }
    }
}

TEST(Latency, TheOtherPlayerMovesEvenlyWhileTheObserverDrainsItsLead) {
    auto harness = session();
    run(*harness, 6);
    const engine_api::Entity remote = runner_of(*harness, 1);
    ensure<engine_api::RemoteInterpolation>(harness->client_app(1).world(), remote);
    harness->client(0).queue_input("test.go 3");
    harness->set_client_frozen(1, true);
    run(*harness, 3);
    harness->set_client_frozen(1, false);
    // Catching up takes well under a second; after that the observer only drains.
    run(*harness, 1);
    std::vector<float> positions;
    bool slowed = false;
    harness->run_frames(frame_ns, 4 * second, [&](std::uint64_t) {
        positions.push_back(drawn(*harness, 1, remote));
        slowed = slowed || harness->client(1).pacing().time_scale() < 1.0F;
    });
    EXPECT_TRUE(slowed) << "the observer drained nothing: the check proves nothing";
    const float expected = 3.0F * static_cast<float>(frame_ns) / 1.0e9F;
    std::string uneven;
    for (std::size_t index = 1; index < positions.size(); ++index) {
        const float ratio = (positions[index] - positions[index - 1]) / expected;
        if (ratio < 0.75F || ratio > 1.25F) {
            uneven += std::format(" {}:{:.2f}", index, ratio);
        }
    }
    EXPECT_EQ(uneven, "");
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
