#include "walker_combat.hpp"

#include <array>
#include <cmath>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <utility>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_api/intangible.hpp"
#include "retreat_engine_api/lag_compensation.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/number_text.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/physics_contract.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/visuals.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "walker.hpp"

namespace retreat::sandbox {
namespace {

namespace api = engine_api;
using coresdk_math::Vec3;

constexpr std::uint32_t shot_damage = 50;
constexpr std::uint32_t down_ticks = 128;  // 2 seconds
constexpr float shot_range = 100.0F;
constexpr std::uint32_t dummy_owner = 99;  // no client has it

constexpr const char* health_widget = "walker_health";
constexpr const char* hits_widget = "walker_hits";
constexpr const char* crosshair_widget = "walker_crosshair";
constexpr const char* help_widget = "walker_help";  // shares the hit counter's panel

// The fire button last tick (this machine's, not simulation state), and the readouts last written.
struct FireButton {
    bool held = false;
};
struct ShownReadouts {
    bool shown = false;
    std::uint32_t health = 0;
    std::uint32_t hits = 0;
};

// Turns a new press of the fire button into one shot command with the view tick.
void send_fire(api::World& world) {
    // A rewind replays recorded inputs; the button's edge belongs to the present.
    if (world.resource<const api::NetReplaying>().replaying) {
        return;
    }
    const bool held = world.resource<const api::InputActions>().is_held("walk_fire");
    auto& button = world.resource<FireButton>();
    const bool pressed = held && !button.held;
    button.held = held;
    if (!pressed || !walker_of(world, world.resource<const api::NetLocalClient>().client_id)) {
        return;
    }
    const std::string line =
        std::format("sandbox.walker_fire {} 0 {}", api::display_number(world.resource<const WalkerAim>().yaw),
                    api::view_tick_for_input(world.resource<const api::NetViewTick>()));
    auto& queue = world.resource<api::NetInputQueue>();
    if (queue.accepting) {
        queue.push(line);
    } else if (const auto result = api::run_command_line(world, line); !result) {
        engine_core::log_error(world, result.error().message);
    }
}

api::CommandResult fire_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto yaw = args.parse<float>(0, "yaw");
    const auto pitch = args.parse<float>(1, "pitch");
    const auto view_tick = args.parse<double>(2, "view_tick");
    if (!yaw || !pitch || !view_tick) {
        return std::unexpected(!yaw ? yaw.error() : (!pitch ? pitch.error() : view_tick.error()));
    }
    if (!std::isfinite(*yaw) || !std::isfinite(*pitch) || !std::isfinite(*view_tick)) {
        return std::unexpected(args.failure("the numbers must be finite"));
    }
    const auto shooter = walker_of(world, world.resource<const api::NetCommandSender>().client_id);
    if (!shooter) {
        return std::unexpected(args.failure("the sender has no walker"));
    }
    if (const auto* health = world.try_get<const WalkerHealth>(*shooter); health != nullptr && health->down_ticks > 0) {
        return std::unexpected(args.failure("a downed walker cannot shoot"));
    }
    const auto* transform = world.try_get<const api::Transform>(*shooter);
    const Vec3 origin = (transform != nullptr ? transform->translation : Vec3{}) + Vec3{0.0F, eye_height, 0.0F};
    const Vec3 aim = coresdk_math::rotate(
        coresdk_math::quat_from_axis_angle({0.0F, 1.0F, 0.0F}, *yaw),
        coresdk_math::rotate(coresdk_math::quat_from_axis_angle({1.0F, 0.0F, 0.0F}, *pitch), Vec3{0.0F, 0.0F, -1.0F}));
    // Downed walkers are intangible: the cast does not meet them.
    const api::RayCast cast{.origin = origin, .direction = aim, .max_distance = shot_range, .exclude = {*shooter}};
    const auto hit = api::cast_ray_at(world, cast, *view_tick);
    if (!hit) {
        return api::CommandOutcome::proceed();
    }
    // The present health decides; only the aim looked into the past.
    if (hurt_walker(world, hit->entity, shot_damage)) {
        if (auto* own = world.try_get<WalkerHealth>(*shooter)) {
            ++own->hits;
        }
    }
    return api::CommandOutcome::proceed();
}

void get_up_again(api::World& world) {
    world.for_each_named_in_name_order<WalkerHealth>([&](api::Entity entity, WalkerHealth& health) {
        if (world.has<api::RetiredEntity>(entity) || health.down_ticks == 0) {
            return;
        }
        if (--health.down_ticks == 0) {
            health.health = full_health;
            world.add<api::PhysicsTeleport>(entity, api::PhysicsTeleport{health.spawn});
            world.remove<api::Intangible>(entity);
        }
    });
}

// Looks only: a downed walker is not drawn.
void hide_downed_walkers(api::World& world) {
    world.for_each_named_in_name_order<const WalkerHealth>([&](api::Entity entity, const WalkerHealth& health) {
        const bool down = health.down_ticks > 0;
        if (down && !world.has<api::HideVisuals>(entity)) {
            world.add<api::HideVisuals>(entity);
        } else if (!down && world.has<api::HideVisuals>(entity)) {
            world.remove<api::HideVisuals>(entity);
        }
    });
}

// Shows the readouts once this machine has a walker, and keeps their text current.
void show_readouts(api::World& world) {
    const auto own = walker_of(world, world.resource<const api::NetLocalClient>().client_id);
    const auto* health = own ? world.try_get<const WalkerHealth>(*own) : nullptr;
    if (health == nullptr) {
        return;
    }
    auto& shown = world.resource<ShownReadouts>();
    // Only on a change, so a script's `ui.set_text` stays until the walker's numbers move.
    if (shown.shown && shown.health == health->health && shown.hits == health->hits) {
        return;
    }
    auto& hud = world.resource<api::UiHud>();
    const std::array<std::pair<const char*, std::string>, 3> texts{{
        {health_widget, std::format("health {}", health->health)},
        {hits_widget, std::format("hits {}", health->hits)},
        {help_widget, "left mouse shoots"},
    }};
    for (const auto& [id, text] : texts) {
        if (const auto* state = hud.widget(id); state != nullptr && state->text != text) {
            hud.set_text(id, text).value();  // the id is registered in install_walker_combat
        }
    }
    if (!shown.shown) {
        for (const char* id : {health_widget, help_widget, hits_widget, crosshair_widget}) {
            hud.set_visible(id, true).value();
        }
    }
    shown = {.shown = true, .health = health->health, .hits = health->hits};
}

api::CommandResult dummy_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto x = args.parse<float>(0, "x");
    const auto z = args.parse<float>(1, "z");
    if (!x || !z) {
        return std::unexpected(!x ? x.error() : z.error());
    }
    return spawn_walker(world, args, dummy_owner, *x, *z);
}

api::CommandResult assert_health_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto expected = args.parse<std::uint32_t>(1, "health");
    if (!name || !expected) {
        return std::unexpected(!name ? name.error() : expected.error());
    }
    const auto entity = world.find_by_name(*name);
    const auto* health = entity ? world.try_get<const WalkerHealth>(*entity) : nullptr;
    if (health == nullptr) {
        return std::unexpected(args.failure(std::format("there is no walker `{}`", *name)));
    }
    if (health->health != *expected) {
        return std::unexpected(
            args.failure(std::format("`{}` has health {}, expected {}", *name, health->health, *expected)));
    }
    return api::CommandOutcome::proceed();
}

}  // namespace

bool hurt_walker(api::World& world, api::Entity target, std::uint32_t damage) {
    auto* health = world.try_get<WalkerHealth>(target);
    if (health == nullptr || health->down_ticks > 0) {
        return false;
    }
    health->health = health->health > damage ? health->health - damage : 0;
    if (health->health == 0) {
        health->down_ticks = down_ticks;
        world.add<api::Intangible>(target);
    }
    return true;
}

void install_walker_combat(api::App& app) {
    api::add_net_contract(app);
    app.insert_resource(FireButton{});
    app.insert_resource(ShownReadouts{});
    api::register_net_state<WalkerHealth>(app.world());
    api::register_command(app, "sandbox.walker_fire", "sandbox.walker_fire <yaw> <pitch> <view_tick>", &fire_command);
    api::register_command(app, "sandbox.walker_dummy", "sandbox.walker_dummy <x> <z>", &dummy_command);
    api::register_command(app, "assert.walker_health", "assert.walker_health <name> <health>", &assert_health_command);
    api::allow_client_command(app, "sandbox.walker_fire");
    api::register_action(
        app,
        {.id = "walk_fire", .command_line = std::string(api::held_only), .default_keys = {api::InputKey::MouseLeft}});

    const auto text = [&app](const char* id, api::HudAnchor anchor, float size) {
        api::register_hud_widget(app, {.id = id, .anchor = anchor, .kind = api::HudKind::text(size)});
    };
    text(hits_widget, api::HudAnchor::TopLeft, 20.0F);
    text(help_widget, api::HudAnchor::TopLeft, 16.0F);
    text(health_widget, api::HudAnchor::BottomLeft, 32.0F);
    api::register_hud_widget(
        app, {.id = crosshair_widget, .anchor = api::HudAnchor::Center, .kind = api::HudKind::crosshair(24.0F)});

    auto& hud = app.world().resource<api::UiHud>();
    const api::SrgbColor panel{0.0F, 0.0F, 0.0F, 0.6F};
    hud.set_style(hits_widget, {.color = api::SrgbColor::white(), .panel = panel}).value();
    hud.set_style(help_widget, {.color = {0.75F, 0.75F, 0.75F, 1.0F}, .panel = panel}).value();
    hud.set_style(health_widget, {.color = {0.5F, 1.0F, 0.5F, 1.0F}, .panel = panel}).value();
    hud.set_style(crosshair_widget, {.color = {1.0F, 0.85F, 0.3F, 1.0F}, .panel = std::nullopt}).value();

    app.add_system(api::Schedule::FixedUpdate, {.id = "sandbox.walker_fire_send",
                                                .run = &send_fire,
                                                .in_sets = {},
                                                .after = {std::string(api::input_actions_set)},
                                                .before = {std::string(api::physics_control_set)}});
    app.add_system(api::Schedule::FixedUpdate, {.id = "sandbox.walker_get_up",
                                                .run = &get_up_again,
                                                .in_sets = {},
                                                .after = {},
                                                .before = {std::string(api::physics_control_set)}});
    app.add_system(api::Schedule::Update, api::system_desc("sandbox.walker_readouts", &show_readouts));
    app.add_system(api::Schedule::Update, api::system_desc("sandbox.walker_hide_downed", &hide_downed_walkers));
}

}  // namespace retreat::sandbox
