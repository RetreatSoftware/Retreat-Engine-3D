#include "walker.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <string>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_engine_api/analog_input.hpp"
#include "retreat_engine_api/character_motion.hpp"
#include "retreat_engine_api/character_visual.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/number_text.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/physics_contract.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/rollback.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/visuals.hpp"
#include "retreat_engine_physics_app/physics_app.hpp"
#include "walker_combat.hpp"

namespace retreat::sandbox {
namespace {

namespace api = engine_api;
using coresdk_math::Vec3;

constexpr float half_height = 0.5F;
constexpr float radius = 0.4F;
constexpr float walk_speed = 4.0F;
constexpr float step_height = 0.35F;
constexpr float max_slope_degrees = 45.0F;
constexpr float walker_gravity = 19.6F;
// Upward speed of a jump (about 1.5 m high under walker_gravity).
constexpr float jump_speed = 7.67F;
// Radians of yaw per count of mouse movement.
constexpr float look_sensitivity = 0.003F;

// The color of each player's walker.
constexpr std::array<Vec3, 4> owner_colors{Vec3{0.9F, 0.75F, 0.2F}, Vec3{0.2F, 0.7F, 0.85F}, Vec3{0.85F, 0.3F, 0.55F},
                                           Vec3{0.45F, 0.8F, 0.3F}};

std::string walker_name(std::optional<std::uint32_t> owner) {
    return owner ? std::format("walker_{}", *owner) : std::string("walker_local");
}

api::CommandResult spawn_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto x = args.parse<float>(0, "x");
    if (!x) {
        return std::unexpected(x.error());
    }
    const auto z = args.parse<float>(1, "z");
    if (!z) {
        return std::unexpected(z.error());
    }
    if (!std::isfinite(*x) || !std::isfinite(*z)) {
        return std::unexpected(args.failure("<x> and <z> must be finite"));
    }
    return spawn_walker(world, args, world.resource<const api::NetCommandSender>().client_id, *x, *z);
}

api::CommandResult input_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto move_x = args.parse<float>(0, "move_x");
    if (!move_x) {
        return std::unexpected(move_x.error());
    }
    const auto move_z = args.parse<float>(1, "move_z");
    if (!move_z) {
        return std::unexpected(move_z.error());
    }
    const auto yaw = args.parse<float>(2, "yaw");
    if (!yaw) {
        return std::unexpected(yaw.error());
    }
    const auto jump = args.parse<std::uint8_t>(3, "jump");
    if (!jump) {
        return std::unexpected(jump.error());
    }
    if (!std::isfinite(*move_x) || !std::isfinite(*move_z) || !std::isfinite(*yaw)) {
        return std::unexpected(args.failure("the numbers must be finite"));
    }
    const auto owner = world.resource<const api::NetCommandSender>().client_id;
    const auto entity = walker_of(world, owner);
    if (!entity) {
        return std::unexpected(args.failure(std::format("there is no `{}`", walker_name(owner))));
    }
    auto& walker = world.get<Walker>(*entity);
    walker.move_x = coresdk_math::clamp(*move_x, -1.0F, 1.0F);
    walker.move_z = coresdk_math::clamp(*move_z, -1.0F, 1.0F);
    walker.yaw = *yaw;
    walker.jump = *jump != 0;
    return api::CommandOutcome::proceed();
}

// Turns this machine's input into its walker's input: a command line for the server (and the prediction) on a
// client, written directly without a network.
void send_input(api::World& world) {
    const auto& analog = world.resource<const api::AnalogInput>();
    auto& aim = world.resource<WalkerAim>();
    aim.yaw -= analog.look().x * look_sensitivity;
    const float move_x = analog.axis("walk_x");
    const float move_z = analog.axis("walk_z");
    const bool jump = world.resource<const api::InputActions>().is_held("walk_jump");
    const auto local = world.resource<const api::NetLocalClient>().client_id;
    auto& queue = world.resource<api::NetInputQueue>();
    world.for_each_named_in_name_order<Walker>([&](api::Entity, Walker& walker) {
        if (walker.owner != local) {
            return;
        }
        if (queue.accepting) {
            queue.push("sandbox.walker_input " + api::display_number(move_x) + " " + api::display_number(move_z) + " " +
                       api::display_number(aim.yaw) + (jump ? " 1" : " 0"));
        } else {
            walker.move_x = move_x;
            walker.move_z = move_z;
            walker.yaw = aim.yaw;
            walker.jump = jump;
        }
    });
}

// Looks, on each machine (a client creates other players' walkers from the server's state): a color per player, the
// own one smoothed over corrections, the others drawn from the server's past, which shots are judged against.
void dress_walkers(api::World& world) {
    const auto local = world.resource<const api::NetLocalClient>().client_id;
    world.for_each_named_in_name_order<const Walker>([&](api::Entity entity, const Walker& walker) {
        if (!world.has<api::CharacterVisual>(entity)) {
            const std::size_t color = walker.owner.value_or(0) % owner_colors.size();
            world.add<api::EntityColor>(entity, api::EntityColor{owner_colors.at(color)});
            world.add<api::CharacterVisual>(entity);
        }
        // Set every time: a client learns its id after it may have created the walker.
        if (local && walker.owner != local) {
            if (!world.has<api::RemoteInterpolation>(entity)) {
                world.add<api::RemoteInterpolation>(entity);
            }
        } else if (!world.has<api::RenderSmoothing>(entity)) {
            world.add<api::RenderSmoothing>(entity);
        }
    });
}

// The module sets the velocity it wants, with its own gravity; the engine's stepping lays it along the ground.
void move_walkers(api::World& world) {
    const float dt = world.resource<const api::FixedTime>().timestep_seconds();
    world.for_each_named_in_name_order<Walker>([&](api::Entity entity, Walker& walker) {
        if (world.has<api::RetiredEntity>(entity)) {
            return;
        }
        const auto* ground = world.try_get<api::CharacterGround>(entity);
        const auto* velocity = world.try_get<api::PhysicsVelocity>(entity);
        if (ground == nullptr || velocity == nullptr) {
            return;  // the body is created this tick
        }
        const float fall = velocity->linear.y - (walker_gravity * dt);
        const float vertical = ground->grounded ? (walker.jump ? jump_speed : 0.0F) : fall;
        Vec3 wish{walker.move_x, 0.0F, walker.move_z};
        const float length = coresdk_math::length(wish);
        if (length > 1.0F) {
            wish = wish * (1.0F / length);
        }
        const Vec3 heading =
            coresdk_math::rotate(coresdk_math::quat_from_axis_angle({0.0F, 1.0F, 0.0F}, walker.yaw), wish);
        world.add<api::PhysicsVelocitySet>(
            entity, api::PhysicsVelocitySet{.value = {heading.x * walk_speed, vertical, heading.z * walk_speed}});
    });
}

}  // namespace

std::optional<api::Entity> walker_of(api::World& world, std::optional<std::uint32_t> owner) {
    std::optional<api::Entity> found;
    world.for_each_named_in_name_order<const Walker>([&](api::Entity entity, const Walker& walker) {
        if (!found && walker.owner == owner && !world.has<api::RetiredEntity>(entity)) {
            found = entity;
        }
    });
    return found;
}

api::CommandResult spawn_walker(api::World& world, const api::CommandArgs& args, std::optional<std::uint32_t> owner,
                                float x, float z) {
    const std::string name = walker_name(owner);
    const auto entity = world.spawn_named(name);
    if (!entity) {
        return std::unexpected(args.failure(std::format("`{}` exists already", name)));
    }
    world.add<api::PhysicsBody>(*entity, api::PhysicsBody::character(half_height, radius));
    engine_physics_app::add_body_mesh(world, *entity, api::PhysicsBody::character(half_height, radius));
    world.add<api::Transform>(*entity, api::Transform{.translation = {x, half_height + radius, z}});
    world.add<Walker>(*entity, Walker{.owner = owner});
    world.add<WalkerHealth>(*entity, WalkerHealth{.spawn = {x, half_height + radius + 0.01F, z}});
    world.add<api::CharacterStepping>(
        *entity, api::CharacterStepping{.max_step_height = step_height, .max_slope_degrees = max_slope_degrees});
    world.add<api::CharacterGround>(*entity, api::CharacterGround{});
    return api::CommandOutcome::proceed();
}

void install_walker(api::App& app) {
    api::add_physics_contract(app);
    api::add_net_contract(app);
    app.insert_resource(WalkerAim{});
    api::register_net_state<Walker>(app.world());
    app.add_system(api::Schedule::Update, api::system_desc("sandbox.walker_dress", &dress_walkers));
    api::register_command(app, "sandbox.walker_spawn", "sandbox.walker_spawn <x> <z>", &spawn_command);
    api::register_command(app, "sandbox.walker_input", "sandbox.walker_input <move_x> <move_z> <yaw> <jump>",
                          &input_command);
    api::allow_client_command(app, "sandbox.walker_spawn");
    api::allow_client_command(app, "sandbox.walker_input");
    const auto held = [&app](const char* id, api::InputKey key) {
        api::register_action(app, {.id = id, .command_line = std::string(api::held_only), .default_keys = {key}});
    };
    held("walk_left", api::InputKey::A);
    held("walk_right", api::InputKey::D);
    held("walk_forward", api::InputKey::W);
    held("walk_back", api::InputKey::S);
    held("walk_jump", api::InputKey::Space);
    api::register_axis(app, {.id = "walk_x", .negative_action = "walk_left", .positive_action = "walk_right"});
    api::register_axis(app, {.id = "walk_z", .negative_action = "walk_forward", .positive_action = "walk_back"});
    app.add_system(api::Schedule::FixedUpdate, {.id = "sandbox.walker_input_send",
                                                .run = &send_input,
                                                .in_sets = {},
                                                .after = {std::string(api::input_actions_set)},
                                                .before = {std::string(api::physics_control_set)}});
    app.add_system(api::Schedule::FixedUpdate, {.id = "sandbox.walker_move",
                                                .run = &move_walkers,
                                                .in_sets = {std::string(api::physics_control_set)},
                                                .after = {},
                                                .before = {}});
}

}  // namespace retreat::sandbox
