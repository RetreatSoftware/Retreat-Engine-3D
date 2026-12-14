// The game of the replication tests: a ground slab, the physics commands, a few replicated components and a
// predicted projectile. Used by the ports of net_harness.rs, net_module_state.rs, net_projectile.rs and
// net_pickups.rs.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/intangible.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/predicted_spawn.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_netcore/harness.hpp"
#include "retreat_engine_netcore/replicated.hpp"
#include "retreat_engine_physics_app/snapshot.hpp"

namespace retreat::engine_netcore::testing {

struct Health {
    std::int32_t points = 0;
    static constexpr engine_api::NetStateInfo net{.id = "test.health"};
    static void net_fields(auto& self, auto&& field) {
        field("points", self.points);
    }
};

struct MatchClock {
    std::uint64_t ticks = 0;
    static constexpr engine_api::NetStateInfo net{.id = "test.match_clock"};
    static void net_fields(auto& self, auto&& field) {
        field("ticks", self.ticks);
    }
};

struct Label {
    std::string text;
    static constexpr engine_api::NetStateInfo net{.id = "test.label"};
    static void net_fields(auto& self, auto&& field) {
        field("text", self.text);
    }
};

// A projectile moving +x each tick.
struct Shot {
    std::int32_t age = 0;
    static constexpr engine_api::NetStateInfo net{.id = "test.shot"};
    static void net_fields(auto& self, auto&& field) {
        field("age", self.age);
    }
};

inline bool live(engine_api::World& world, engine_api::Entity entity) {
    return !world.has<engine_api::RetiredEntity>(entity);
}

// `test.add <name> <amount>`: adds to the entity's health, creating the entity if needed.
inline engine_api::CommandResult add_health(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto name = args.parse<std::string>(0, "name");
    const auto amount = args.parse<std::int32_t>(1, "amount");
    if (!name || !amount) {
        return std::unexpected(args.failure("test.add <name> <amount>"));
    }
    const auto found = world.find_by_name(*name);
    const engine_api::Entity entity = found ? *found : *world.spawn_named(*name);
    const auto* health = world.try_get<const Health>(entity);
    world.add<Health>(entity, Health{.points = (health != nullptr ? health->points : 0) + *amount});
    return engine_api::CommandOutcome::proceed();
}

inline engine_api::CommandResult start_clock(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    world.add<MatchClock>(*world.spawn_named(*name), MatchClock{});
    return engine_api::CommandOutcome::proceed();
}

// `test.forget <name>`: removes an entity; no client may ask a server for it.
inline engine_api::CommandResult forget(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto found = world.find_by_name(*name);
    if (!found) {
        return std::unexpected(args.failure("there is no such entity"));
    }
    world.add<engine_api::RemoveNetEntity>(*found);
    return engine_api::CommandOutcome::proceed();
}

inline engine_api::CommandResult fire(engine_api::World& world, const engine_api::CommandArgs&) {
    const engine_api::Entity shot = engine_api::spawn_predicted(world, "shot");
    world.add<Shot>(shot, Shot{});
    world.add<engine_api::NetPose>(shot, engine_api::NetPose{.translation = {0.0F, 2.0F, 0.0F}, .rotation = {}});
    return engine_api::CommandOutcome::proceed();
}

inline void advance(engine_api::World& world) {
    world.for_each_named_in_name_order<MatchClock>([&](engine_api::Entity entity, MatchClock& clock) {
        if (live(world, entity)) {
            ++clock.ticks;
        }
    });
    world.for_each_named_in_name_order<Shot, engine_api::NetPose>(
        [&](engine_api::Entity entity, Shot& shot, engine_api::NetPose& pose) {
            if (live(world, entity)) {
                ++shot.age;
                pose.translation.x += 0.125F;
                if (shot.age >= 60) {
                    world.add<engine_api::RemoveNetEntity>(entity);
                }
            }
        });
}

inline void add_game(engine_api::App& app) {
    engine_api::World& world = app.world();
    const engine_api::Entity ground = *world.spawn_named("ground");
    world.add<engine_api::Transform>(ground, engine_api::Transform{.translation = {0.0F, -0.5F, 0.0F}});
    world.add<engine_api::PhysicsBody>(
        ground, engine_api::PhysicsBody{.kind = engine_api::PhysicsBodyKind::Fixed,
                                        .shape = engine_api::PhysicsShape::cuboid({30.0F, 0.5F, 30.0F})});
    engine_api::register_net_state<Health>(world);
    engine_api::register_net_state<MatchClock>(world);
    engine_api::register_net_state<Label>(world);
    engine_api::register_net_state<Shot>(world);
    engine_api::register_command(app, "test.add", "test.add <name> <amount>", &add_health);
    engine_api::register_command(app, "test.clock", "test.clock <name>", &start_clock);
    engine_api::register_command(app, "test.forget", "test.forget <name>", &forget);
    engine_api::register_command(app, "test.fire", "test.fire", &fire);
    app.add_system(engine_api::Schedule::FixedUpdate, engine_api::system_desc("test.advance", &advance));
}

inline HarnessConfig net_config(std::int64_t margin, engine_net::LinkConditions up, engine_net::LinkConditions down,
                                std::uint64_t seed = 11) {
    HarnessConfig config;
    config.margin_ticks = margin;
    config.up = up;
    config.down = down;
    config.seed = seed;
    config.allowed_commands = {"physics.spawn_box", "physics.push", "physics.remove", "net.remove",
                               "test.add",          "test.clock",   "test.fire"};
    return config;
}

inline engine_net::LinkConditions link(std::uint32_t latency = 0, std::uint32_t jitter = 0, float loss = 0.0F) {
    return {.latency_ticks = latency, .jitter_ticks = jitter, .loss = loss};
}

// A line a player makes: (tick, client, line).
struct PlanLine {
    std::uint64_t tick = 0;
    std::size_t client = 0;
    const char* line = "";
};

inline void run_plan(NetHarness& harness, const std::vector<PlanLine>& plan, std::uint64_t ticks) {
    for (std::uint64_t tick = 1; tick <= ticks; ++tick) {
        for (const PlanLine& step : plan) {
            if (step.tick == tick) {
                harness.client(step.client).queue_input(step.line);
            }
        }
        harness.step();
    }
}

inline std::vector<PlanLine> two_box_plan() {
    return {
        {.tick = 5, .client = 0, .line = "physics.spawn_box a 0 3 0 1"},
        {.tick = 12, .client = 0, .line = "physics.push a 3 0 0"},
        {.tick = 30, .client = 0, .line = "physics.spawn_box b 2 5 0 1"},
    };
}

inline std::uint64_t hash(engine_api::App& app) {
    return engine_physics_app::compute_state_hash(app.world()).value;
}

// The dynamic bodies this machine replicates (the ground is fixed, so it is not listed).
inline std::vector<std::string> body_names(engine_api::App& app) {
    std::vector<std::string> names;
    for (const BodyState& body : read_replicated_state(app.world()).bodies) {
        names.push_back(body.name);
    }
    return names;
}

// -1 when this machine has no live entity of that name with health.
inline std::int32_t health(engine_api::App& app, const std::string& name) {
    const auto entity = app.world().find_by_name(name);
    if (!entity || !live(app.world(), *entity)) {
        return -1;
    }
    const auto* value = app.world().try_get<const Health>(*entity);
    return value != nullptr ? value->points : -1;
}

}  // namespace retreat::engine_netcore::testing
