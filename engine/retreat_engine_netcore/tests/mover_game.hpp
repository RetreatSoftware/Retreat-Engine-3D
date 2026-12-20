// The character game of the pacing tests (port of the harness of net_character.rs): a character per client, driven
// by `test.drive <move_x>` lines its client queues every tick. `test.axis <move_x>` on a client is the held key.
#pragma once

#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/view_install.hpp"
#include "retreat_engine_netcore/harness.hpp"

namespace retreat::engine_netcore::testing {

inline constexpr float mover_speed = 4.0F;

struct Mover {
    std::uint32_t owner = 0;
    float move_x = 0.0F;
    static constexpr engine_api::NetStateInfo net{.id = "test.mover"};
    static void net_fields(auto& self, auto&& field) {
        field("owner", self.owner);
        field("move_x", self.move_x);
    }
};

struct Axis {
    float move_x = 0.0F;
};

inline engine_api::CommandResult drive_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto move_x = args.parse<float>(0, "move_x");
    if (!move_x) {
        return std::unexpected(move_x.error());
    }
    const auto sender = world.resource<engine_api::NetCommandSender>().client_id;
    if (!sender.has_value()) {
        return std::unexpected(args.failure("only a client drives"));
    }
    world.for_each_named_in_name_order<Mover>([&](engine_api::Entity, Mover& mover) {
        if (mover.owner == *sender) {
            mover.move_x = *move_x;
        }
    });
    return engine_api::CommandOutcome::proceed();
}

inline engine_api::CommandResult axis_command(engine_api::World& world, const engine_api::CommandArgs& args) {
    const auto move_x = args.parse<float>(0, "move_x");
    if (!move_x) {
        return std::unexpected(move_x.error());
    }
    world.resource<Axis>().move_x = *move_x;
    return engine_api::CommandOutcome::proceed();
}

inline void send_drive(engine_api::World& world) {
    if (world.resource<engine_api::NetLocalClient>().client_id.has_value()) {
        world.resource<engine_api::NetInputQueue>().push(std::format("test.drive {}", world.resource<Axis>().move_x));
    }
}

inline void drive_movers(engine_api::World& world) {
    world.for_each_named_in_name_order<const Mover>([&](engine_api::Entity entity, const Mover& mover) {
        if (world.has<engine_api::RetiredEntity>(entity)) {
            return;
        }
        const auto* velocity = world.try_get<const engine_api::PhysicsVelocity>(entity);
        const float falling = velocity != nullptr ? velocity->linear.y : 0.0F;
        world.add<engine_api::PhysicsVelocitySet>(
            entity, engine_api::PhysicsVelocitySet{{mover.move_x * mover_speed, falling, 0.0F}});
    });
}

inline void add_mover_game(engine_api::App& app) {
    engine_api::World& world = app.world();
    engine_core::install_view(app);
    world.init_resource<Axis>();
    const engine_api::Entity ground = *world.spawn_named("ground");
    world.add<engine_api::Transform>(ground, engine_api::Transform{.translation = {0.0F, -0.5F, 0.0F}});
    world.add<engine_api::PhysicsBody>(
        ground, engine_api::PhysicsBody{.kind = engine_api::PhysicsBodyKind::Fixed,
                                        .shape = engine_api::PhysicsShape::cuboid({200.0F, 0.5F, 30.0F})});
    engine_api::register_net_state<Mover>(world);
    engine_api::register_command(app, "test.drive", "test.drive <move_x>", &drive_command);
    engine_api::register_command(app, "test.axis", "test.axis <move_x>", &axis_command);
    app.add_system(engine_api::Schedule::FixedUpdate, engine_api::system_desc("test.send_drive", &send_drive));
    app.add_system(engine_api::Schedule::FixedUpdate,
                   engine_api::system_desc("test.drive_movers", &drive_movers, {}, {},
                                           {std::string(engine_api::physics_control_set)}));
}

inline void spawn_mover(engine_api::World& world, const std::string& name, std::uint32_t owner, float x, float z) {
    const engine_api::Entity entity = *world.spawn_named(name);
    world.add<engine_api::Transform>(entity, engine_api::Transform{.translation = {x, 0.9F, z}});
    world.add<engine_api::PhysicsBody>(entity, engine_api::PhysicsBody::character(0.5F, 0.4F));
    world.add<Mover>(entity, Mover{.owner = owner});
}

inline HarnessConfig mover_config(std::int64_t margin, engine_net::LinkConditions conditions, std::uint64_t seed) {
    HarnessConfig config;
    config.margin_ticks = margin;
    config.up = conditions;
    config.down = conditions;
    config.seed = seed;
    config.allowed_commands = {"test.drive"};
    return config;
}

// Two joined clients, each with a character the server spawned.
inline std::unique_ptr<NetHarness> mover_harness(std::int64_t margin, engine_net::LinkConditions conditions,
                                                 std::uint32_t clients = 2,
                                                 std::optional<ServerLimits> limits = std::nullopt) {
    HarnessConfig config = mover_config(margin, conditions, 21);
    if (limits) {
        config.limits = *limits;
    }
    auto harness = std::make_unique<NetHarness>(config, clients, &add_mover_game);
    static_cast<void>(harness->run_until_joined(600));
    for (std::uint32_t owner = 0; owner < clients; ++owner) {
        spawn_mover(harness->server_app().world(), std::format("mover_{}", owner), owner, 0.0F,
                    3.0F * static_cast<float>(owner));
    }
    harness->run(40);
    return harness;
}

inline float position_x(engine_api::App& app, const std::string& name) {
    const auto entity = app.world().find_by_name(name);
    return entity ? app.world().get<const engine_api::Transform>(*entity).translation.x : -1.0e9F;
}

}  // namespace retreat::engine_netcore::testing
