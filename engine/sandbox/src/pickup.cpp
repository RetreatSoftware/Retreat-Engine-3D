#include "pickup.hpp"

#include <cmath>
#include <expected>
#include <format>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/visuals.hpp"

namespace retreat::sandbox {
namespace {

namespace api = engine_api;

// A pickup's synced state.
struct Pickup {
    bool available = true;

    static constexpr api::NetStateInfo net{.id = "sandbox.pickup"};
    static void net_fields(auto& self, auto&& field) {
        field("available", self.available);
    }
};

// Looks, on each machine, from the synced state alone.
void dress_pickups(api::World& world) {
    world.for_each_named_in_name_order<Pickup>([&world](api::Entity entity, const Pickup& pickup) {
        if (world.has<api::RetiredEntity>(entity)) {
            return;
        }
        if (!world.has<api::BoxVisual>(entity)) {
            world.add<api::BoxVisual>(entity, api::BoxVisual{.size = {0.7F, 0.4F, 0.5F}, .color = {0.2F, 0.8F, 0.9F}});
            world.add<api::VisualMotion>(entity,
                                         api::VisualMotion{.turn = 1.5F, .bob_height = 0.2F, .bob_seconds = 2.0F});
        }
        if (pickup.available == world.has<api::HideVisuals>(entity)) {
            if (pickup.available) {
                world.remove<api::HideVisuals>(entity);
            } else {
                world.add<api::HideVisuals>(entity);
            }
        }
    });
}

api::CommandResult spawn_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto x = args.parse<float>(1, "x");
    const auto y = args.parse<float>(2, "y");
    const auto z = args.parse<float>(3, "z");
    if (!name) {
        return std::unexpected(name.error());
    }
    for (const auto* number : {&x, &y, &z}) {
        if (!*number) {
            return std::unexpected(number->error());
        }
    }
    if (!std::isfinite(*x) || !std::isfinite(*y) || !std::isfinite(*z)) {
        return std::unexpected(args.failure("the position is finite"));
    }
    if (world.find_by_name(*name)) {
        return std::unexpected(args.failure(std::format("the name `{}` is taken", *name)));
    }
    const auto entity = world.spawn_named(*name);
    if (!entity) {
        return std::unexpected(args.failure(entity.error().message));
    }
    world.add<Pickup>(*entity);
    world.add<api::NetPose>(*entity, api::NetPose{.translation = {*x, *y, *z}});
    return api::CommandOutcome::proceed();
}

api::CommandResult set_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto word = args.parse<std::string>(1, "available|taken");
    if (!name) {
        return std::unexpected(name.error());
    }
    if (!word) {
        return std::unexpected(word.error());
    }
    if (*word != "available" && *word != "taken") {
        return std::unexpected(args.failure("expected `available` or `taken`, got `" + *word + "`"));
    }
    const auto entity = world.find_by_name(*name);
    Pickup* pickup = entity ? world.try_get<Pickup>(*entity) : nullptr;
    if (pickup == nullptr) {
        return std::unexpected(args.failure(std::format("there is no pickup `{}`", *name)));
    }
    pickup->available = *word == "available";
    return api::CommandOutcome::proceed();
}

}  // namespace

void install_pickup(api::App& app) {
    api::register_net_state<Pickup>(app.world());
    api::register_command(app, "sandbox.pickup_spawn", "sandbox.pickup_spawn <name> <x> <y> <z>", &spawn_command);
    api::register_command(app, "sandbox.pickup_set", "sandbox.pickup_set <name> <available|taken>", &set_command);
    app.add_system(api::Schedule::Update, api::system_desc("sandbox.dress_pickups", &dress_pickups));
}

}  // namespace retreat::sandbox
