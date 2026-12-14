// A demo of what a projectile module uses (port of sandbox/src/walker_rocket.rs; it is not the arena's launcher): a
// predicted spawn (spawn_predicted) moved by its synced NetPose, drawn as a SphereVisual (the own rocket at the
// predicted present, others in the server's past), and an explosion shown and heard once.
//
// - `sandbox.walker_rocket <yaw> <pitch>`: the sender's walker launches a rocket (right mouse button).
// - `assert.walker_rockets <count>`.
#include <cmath>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/number_text.hpp"
#include "retreat_engine_api/physics_contract.hpp"
#include "retreat_engine_api/physics_queries.hpp"
#include "retreat_engine_api/predicted_spawn.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/sound.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/visual_effects.hpp"
#include "retreat_engine_api/visuals.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "walker.hpp"
#include "walker_combat.hpp"

namespace retreat::sandbox {
namespace {

namespace api = engine_api;
using coresdk_math::Vec3;

constexpr float rocket_speed = 12.0F;
constexpr float rocket_radius = 0.15F;
constexpr std::uint32_t rocket_damage = 100;
constexpr float blast_radius = 2.0F;
constexpr std::uint32_t flight_ticks = 192;  // one that hits nothing explodes after 3 seconds
constexpr std::uint32_t linger_ticks = 16;   // an exploded one stays, so every client hears of it
constexpr Vec3 rocket_color{1.0F, 0.45F, 0.1F};

// A rocket's synced state; its position is its NetPose.
struct Rocket {
    std::optional<std::uint32_t> owner;
    Vec3 direction;
    std::uint32_t age = 0;
    std::uint32_t exploded = 0;  // ticks since it exploded; 0 while it flies

    static constexpr api::NetStateInfo net{.id = "sandbox.rocket"};
    static void net_fields(auto& self, auto&& field) {
        field("owner", self.owner);
        field("direction", self.direction);
        field("age", self.age);
        field("exploded", self.exploded);
    }
};

struct RocketButton {
    bool held = false;
};

// Turns a new press of the rocket button into one command.
void send_rocket(api::World& world) {
    if (world.resource<const api::NetReplaying>().replaying) {
        return;
    }
    const bool held = world.resource<const api::InputActions>().is_held("walk_rocket");
    auto& button = world.resource<RocketButton>();
    const bool pressed = held && !button.held;
    button.held = held;
    if (!pressed || !walker_of(world, world.resource<const api::NetLocalClient>().client_id)) {
        return;
    }
    const std::string line =
        std::format("sandbox.walker_rocket {} 0", api::display_number(world.resource<const WalkerAim>().yaw));
    auto& queue = world.resource<api::NetInputQueue>();
    if (queue.accepting) {
        queue.push(line);
    } else if (const auto result = api::run_command_line(world, line); !result) {
        engine_core::log_error(world, result.error().message);
    }
}

api::CommandResult rocket_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto yaw = args.parse<float>(0, "yaw");
    const auto pitch = args.parse<float>(1, "pitch");
    if (!yaw || !pitch) {
        return std::unexpected(!yaw ? yaw.error() : pitch.error());
    }
    if (!std::isfinite(*yaw) || !std::isfinite(*pitch)) {
        return std::unexpected(args.failure("the numbers must be finite"));
    }
    const auto owner = world.resource<const api::NetCommandSender>().client_id;
    const auto shooter = walker_of(world, owner);
    if (!shooter) {
        return std::unexpected(args.failure("the sender has no walker"));
    }
    if (const auto* health = world.try_get<const WalkerHealth>(*shooter); health != nullptr && health->down_ticks > 0) {
        return std::unexpected(args.failure("a downed walker cannot shoot"));
    }
    const auto* transform = world.try_get<const api::Transform>(*shooter);
    const Vec3 eyes = (transform != nullptr ? transform->translation : Vec3{}) + Vec3{0.0F, eye_height, 0.0F};
    const Vec3 direction = coresdk_math::rotate(
        coresdk_math::quat_from_axis_angle({0.0F, 1.0F, 0.0F}, *yaw),
        coresdk_math::rotate(coresdk_math::quat_from_axis_angle({1.0F, 0.0F, 0.0F}, *pitch), Vec3{0.0F, 0.0F, -1.0F}));
    const api::Entity rocket = api::spawn_predicted(world, "rocket");
    world.add<Rocket>(rocket, Rocket{.owner = owner, .direction = direction});
    world.add<api::NetPose>(rocket, api::NetPose{.translation = eyes});
    world.add<api::Transform>(rocket, api::Transform{.translation = eyes});
    return api::CommandOutcome::proceed();
}

void explode(api::World& world, const std::string& name, const Rocket& rocket, Vec3 center) {
    world.for_each_named_in_name_order<const Walker>([&](api::Entity entity, const Walker&) {
        const auto* transform = world.try_get<const api::Transform>(entity);
        if (!world.has<api::RetiredEntity>(entity) && transform != nullptr &&
            coresdk_math::length(transform->translation - center) <= blast_radius) {
            hurt_walker(world, entity, rocket_damage);
        }
    });
    const auto local = world.resource<const api::NetLocalClient>().client_id;
    // Another player's rocket is drawn in the past, so its explosion waits for the view too.
    const api::EffectTime time =
        local && rocket.owner != local ? api::EffectTime::RemoteView : api::EffectTime::Present;
    world.resource<api::VisualEffects>().play(api::VisualEffect{.id = name + "/boom",
                                                                .position = center,
                                                                .radius = blast_radius,
                                                                .color = rocket_color,
                                                                .glow = 2.0F,
                                                                .ticks = 24,
                                                                .time = time});
    world.resource<api::SoundEvents>().play(
        api::SoundEvent{.id = name + "/boom",
                        .path = "sounds/tone.wav",
                        .volume = 0.2F,
                        .at = api::SoundPosition{.position = center, .reach = api::default_sound_reach},
                        .time = time});
}

// Moves every rocket in name order, explodes it on what it meets, and removes it later.
void fly_rockets(api::World& world) {
    const float dt = world.resource<const api::FixedTime>().timestep_seconds();
    world.for_each_named_in_name_order<Rocket, api::NetPose>(
        [&](api::Entity entity, Rocket& rocket_ref, api::NetPose& pose_ref) {
            if (world.has<api::RetiredEntity>(entity)) {
                return;
            }
            // Copies: exploding adds components, which may move these.
            Rocket rocket = rocket_ref;
            api::NetPose pose = pose_ref;
            if (rocket.exploded > 0) {
                if (++rocket.exploded > linger_ticks) {
                    world.add<api::RemoveNetEntity>(entity);
                }
            } else {
                ++rocket.age;
                const float step = rocket_speed * dt;
                const auto own = walker_of(world, rocket.owner);
                api::ShapeCast cast{.shape = api::PhysicsShape::ball(rocket_radius),
                                    .origin = pose.translation,
                                    .direction = rocket.direction,
                                    .max_distance = step};
                if (own) {
                    cast.exclude.push_back(*own);
                }
                const auto hit = api::cast_shape(world, cast);
                pose.translation = pose.translation + (rocket.direction * (hit ? hit->distance : step));
                if (hit || rocket.age >= flight_ticks) {
                    rocket.exploded = 1;
                    explode(world, std::string(world.name_of(entity).value_or("")), rocket, pose.translation);
                }
            }
            world.add<Rocket>(entity, rocket);
            world.add<api::NetPose>(entity, pose);
        });
}

// Looks, on each machine. Safe to run again on a re-added rocket.
void dress_rockets(api::World& world) {
    const auto local = world.resource<const api::NetLocalClient>().client_id;
    world.for_each_named_in_name_order<const Rocket>([&](api::Entity entity, const Rocket& rocket) {
        if (!world.has<api::SphereVisual>(entity)) {
            world.add<api::SphereVisual>(
                entity, api::SphereVisual{.radius = rocket_radius, .color = rocket_color, .glow = 1.5F});
            if (local && rocket.owner != local) {
                world.add<api::RemoteInterpolation>(entity);
            } else {
                world.add<api::RenderSmoothing>(entity);
            }
        }
        // The own rocket vanishes into its explosion; another's goes when the view passes it.
        if (!local || rocket.owner == local) {
            if (rocket.exploded > 0 && !world.has<api::HideVisuals>(entity)) {
                world.add<api::HideVisuals>(entity);
            } else if (rocket.exploded == 0 && world.has<api::HideVisuals>(entity)) {
                world.remove<api::HideVisuals>(entity);
            }
        }
    });
}

api::CommandResult assert_rockets_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::uint32_t>(0, "count");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    std::uint32_t found = 0;
    world.for_each_named_in_name_order<const Rocket>(
        [&](api::Entity entity, const Rocket&) { found += world.has<api::RetiredEntity>(entity) ? 0U : 1U; });
    if (found != *expected) {
        return std::unexpected(args.failure(std::format("there are {} rockets, expected {}", found, *expected)));
    }
    return api::CommandOutcome::proceed();
}

}  // namespace

void install_walker_rocket(api::App& app) {
    api::add_net_contract(app);
    api::add_sound_contract(app);
    api::add_visual_effect_contract(app);
    app.insert_resource(RocketButton{});
    api::register_net_state<Rocket>(app.world());
    api::register_command(app, "sandbox.walker_rocket", "sandbox.walker_rocket <yaw> <pitch>", &rocket_command);
    api::register_command(app, "assert.walker_rockets", "assert.walker_rockets <count>", &assert_rockets_command);
    api::allow_client_command(app, "sandbox.walker_rocket");
    api::register_action(app, {.id = "walk_rocket",
                               .command_line = std::string(api::held_only),
                               .default_keys = {api::InputKey::MouseRight}});
    app.add_system(api::Schedule::FixedUpdate, {.id = "sandbox.walker_rocket_send",
                                                .run = &send_rocket,
                                                .in_sets = {},
                                                .after = {std::string(api::input_actions_set)},
                                                .before = {std::string(api::physics_control_set)}});
    app.add_system(api::Schedule::FixedUpdate, {.id = "sandbox.walker_rockets_fly",
                                                .run = &fly_rockets,
                                                .in_sets = {std::string(api::physics_control_set)},
                                                .after = {},
                                                .before = {}});
    app.add_system(api::Schedule::Update, api::system_desc("sandbox.walker_rockets_dress", &dress_rockets));
}

}  // namespace retreat::sandbox
