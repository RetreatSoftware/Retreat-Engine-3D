// The install function and the commands that spawn, move and remove bodies (the Rust ids, arguments and messages).
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "internal.hpp"
#include "retreat_coresdk_math/trig.hpp"
#include "retreat_engine_api/character_motion.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/intangible.hpp"
#include "retreat_engine_api/map_zones.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/number_text.hpp"
#include "retreat_engine_api/physics_contract.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/rollback.hpp"
#include "retreat_engine_assets/shapes.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_physics/finite.hpp"
#include "vec_text.hpp"

namespace retreat::engine_physics_app {
namespace {

using coresdk_math::Vec3;
using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::display_number;
using engine_api::Entity;
using engine_api::PhysicsBody;
using engine_api::PhysicsBodyKind;
using engine_api::PhysicsShape;
using engine_api::World;
using engine_physics::is_finite;

[[nodiscard]] std::unexpected<CommandError> fail(const CommandArgs& args, const std::string& message) {
    return std::unexpected(args.failure(message));
}

// `count` numbers from argument `first` on, named by `names`.
template <std::size_t count>
[[nodiscard]] std::expected<std::array<float, count>, CommandError> numbers(
    const CommandArgs& args, std::size_t first, const std::array<std::string_view, count>& names) {
    std::array<float, count> values{};
    for (std::size_t i = 0; i < count; ++i) {
        const auto value = args.parse<float>(first + i, names[i]);
        if (!value) {
            return std::unexpected(value.error());
        }
        values[i] = *value;
    }
    return values;
}

// The arguments `<name> <numbers...>`.
template <std::size_t count>
struct Named {
    std::string name;
    std::array<float, count> values{};
};

template <std::size_t count>
[[nodiscard]] std::expected<Named<count>, CommandError> named_numbers(
    const CommandArgs& args, const std::array<std::string_view, count>& names) {
    if (const auto arguments = args.expect_count(count + 1); !arguments) {
        return std::unexpected(arguments.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto values = numbers<count>(args, 1, names);
    if (!values) {
        return std::unexpected(values.error());
    }
    return Named<count>{.name = *name, .values = *values};
}

[[nodiscard]] std::expected<Entity, CommandError> body_entity(World& world, const CommandArgs& args,
                                                              const std::string& name) {
    const auto entity = engine_api::find_unique_entity_by_name(world, args, name);
    if (entity && !world.has<PhysicsBody>(*entity)) {
        return fail(args, "`" + name + "` is not a physics body");
    }
    return entity;
}

[[nodiscard]] CommandResult spawn(World& world, const CommandArgs& args, const std::string& name,
                                  const PhysicsBody& body, const engine_api::Transform& transform) {
    if (!body.shape.is_valid() || !is_finite(transform.translation)) {
        return fail(args, "sizes must be greater than 0 and every number finite");
    }
    if (const auto free = engine_api::ensure_name_is_free_for_command(world, args, name); !free) {
        return std::unexpected(free.error());
    }
    const auto entity = world.spawn_named(name);
    if (!entity) {
        return fail(args, entity.error().message);
    }
    world.add<PhysicsBody>(*entity, body);
    world.add<engine_api::Transform>(*entity, transform);
    world.add<engine_api::Replicated>(*entity, engine_api::Replicated::full());
    world.add<PhysicsBox>(*entity);
    add_body_mesh(world, *entity, body);
    return CommandOutcome::proceed();
}

// `physics.spawn_box <name> <x> <y> <z> <size>`
CommandResult spawn_box_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<4>(args, {"x", "y", "z", "size"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const auto& v = in->values;
    if (!(v[3] > 0.0F)) {
        return fail(args, "<size> must be greater than 0, got " + display_number(v[3]));
    }
    return spawn(world, args, in->name, PhysicsBody::dynamic_cube(v[3]), {.translation = {v[0], v[1], v[2]}});
}

[[nodiscard]] PhysicsBody fixed_box(float size_x, float size_y, float size_z) {
    return {.kind = PhysicsBodyKind::Fixed,
            .shape = PhysicsShape::cuboid({size_x / 2.0F, size_y / 2.0F, size_z / 2.0F})};
}

// `physics.spawn_wall <name> <x> <y> <z> <size_x> <size_y> <size_z>`
CommandResult spawn_wall_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<6>(args, {"x", "y", "z", "size_x", "size_y", "size_z"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const auto& v = in->values;
    return spawn(world, args, in->name, fixed_box(v[3], v[4], v[5]), {.translation = {v[0], v[1], v[2]}});
}

// `physics.spawn_ramp <name> <x> <y> <z> <size_x> <size_y> <size_z> <degrees>`: tilted about z.
CommandResult spawn_ramp_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<7>(args, {"x", "y", "z", "size_x", "size_y", "size_z", "degrees"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const auto& v = in->values;
    if (!std::isfinite(v[6])) {
        return fail(args, "<degrees> must be finite");
    }
    const auto rotation = coresdk_math::quat_from_axis_angle({0.0F, 0.0F, 1.0F}, v[6] * (coresdk_math::pi / 180.0F));
    return spawn(world, args, in->name, fixed_box(v[3], v[4], v[5]),
                 {.translation = {v[0], v[1], v[2]}, .rotation = rotation});
}

// `physics.spawn_character <name> <x> <y> <z> <half_height> <radius>`
CommandResult spawn_character_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<5>(args, {"x", "y", "z", "half_height", "radius"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const auto& v = in->values;
    return spawn(world, args, in->name, PhysicsBody::character(v[3], v[4]), {.translation = {v[0], v[1], v[2]}});
}

// `physics.set_velocity <name> <vx> <vy> <vz>`
CommandResult set_velocity_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<3>(args, {"vx", "vy", "vz"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const Vec3 velocity{in->values[0], in->values[1], in->values[2]};
    if (!is_finite(velocity)) {
        return fail(args, "the velocity must be finite, got " + display(velocity));
    }
    const auto entity = body_entity(world, args, in->name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    world.add<engine_api::PhysicsVelocitySet>(*entity, engine_api::PhysicsVelocitySet{.value = velocity});
    return CommandOutcome::proceed();
}

// `physics.teleport <name> <x> <y> <z>`
CommandResult teleport_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<3>(args, {"x", "y", "z"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const Vec3 position{in->values[0], in->values[1], in->values[2]};
    if (!is_finite(position)) {
        return fail(args, "the position must be finite, got " + display(position));
    }
    const auto entity = body_entity(world, args, in->name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    world.add<engine_api::PhysicsTeleport>(*entity, engine_api::PhysicsTeleport{.position = position});
    return CommandOutcome::proceed();
}

// `physics.push <name> <vx> <vy> <vz>`: adds a velocity change at once.
CommandResult push_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<3>(args, {"vx", "vy", "vz"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const Vec3 change{in->values[0], in->values[1], in->values[2]};
    if (!is_finite(change)) {
        return fail(args, "the velocity change must be finite, got " + display(change));
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, in->name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    const auto* link = world.try_get<const PhysicsLink>(*entity);
    if (link == nullptr) {
        return fail(args,
                    "`" + in->name + "` has no physics body yet (a body is created on the tick after it is spawned)");
    }
    if (link->body.is_static()) {
        return fail(args, "`" + in->name + "` is a fixed body and cannot be pushed");
    }
    auto& physics = world.resource<PhysicsScene>().world;
    if (const auto pushed = physics.add_linear_velocity(link->body, change); !pushed) {
        return fail(args, engine_physics::describe(pushed.error()));
    }
    sync_body_readouts(world);
    return CommandOutcome::proceed();
}

// `physics.set_intangible <name> <0|1>`
CommandResult set_intangible_command(World& world, const CommandArgs& args) {
    if (const auto arguments = args.expect_count(2); !arguments) {
        return std::unexpected(arguments.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto on = args.parse<std::uint8_t>(1, "on");
    if (!name || !on) {
        return std::unexpected(!name ? name.error() : on.error());
    }
    const auto entity = body_entity(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    if (*on != 0) {
        world.add<engine_api::Intangible>(*entity);
    } else {
        world.remove<engine_api::Intangible>(*entity);
    }
    // At once, so a cast on the same tick agrees.
    if (const auto* link = world.try_get<const PhysicsLink>(*entity)) {
        expect_done(world, world.resource<PhysicsScene>().world.set_intangible(link->body, *on != 0));
    }
    return CommandOutcome::proceed();
}

// `physics.remove <name>`
CommandResult remove_command(World& world, const CommandArgs& args) {
    if (const auto arguments = args.expect_count(1); !arguments) {
        return std::unexpected(arguments.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto entity = body_entity(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    world.add<engine_api::RemovePhysicsBody>(*entity);
    return CommandOutcome::proceed();
}

// `physics.reset`: removes every box made by a spawn command.
CommandResult reset_command(World& world, const CommandArgs& args) {
    if (const auto arguments = args.expect_count(0); !arguments) {
        return std::unexpected(arguments.error());
    }
    for (const Entity entity : world.holders_of<PhysicsBox>()) {
        static_cast<void>(world.despawn(entity));
    }
    return CommandOutcome::proceed();
}

// `physics.set_stepping <name> <step_height> <slope_degrees>`
CommandResult set_stepping_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<2>(args, {"step_height", "slope_degrees"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const engine_api::CharacterStepping settings{.max_step_height = in->values[0], .max_slope_degrees = in->values[1]};
    if (!(settings.max_step_height >= 0.0F && settings.max_slope_degrees >= 0.0F &&
          settings.max_slope_degrees < 90.0F)) {
        return fail(args, "the step height is at least 0 and the slope from 0 to below 90");
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, in->name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    world.add<engine_api::CharacterStepping>(*entity, settings);
    return CommandOutcome::proceed();
}

// `assert.velocity <name> <vx> <vy> <vz> <tolerance>`
CommandResult assert_velocity_command(World& world, const CommandArgs& args) {
    const auto in = named_numbers<4>(args, {"vx", "vy", "vz", "tolerance"});
    if (!in) {
        return std::unexpected(in.error());
    }
    const Vec3 expected{in->values[0], in->values[1], in->values[2]};
    const float tolerance = in->values[3];
    const auto entity = engine_api::find_unique_entity_by_name(world, args, in->name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    const auto* velocity = world.try_get<const engine_api::PhysicsVelocity>(*entity);
    if (velocity == nullptr) {
        return fail(args, "`" + in->name + "` is not a physics body");
    }
    if (coresdk_math::length(velocity->linear - expected) <= tolerance) {
        return CommandOutcome::proceed();
    }
    return fail(args, "`" + in->name + "` moves at " + display(velocity->linear) + ", expected " + display(expected) +
                          " within " + display_number(tolerance));
}

// `assert.grounded <name> <true|false>`
CommandResult assert_grounded_command(World& world, const CommandArgs& args) {
    if (const auto arguments = args.expect_count(2); !arguments) {
        return std::unexpected(arguments.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto expected = args.parse<bool>(1, "grounded");
    if (!name || !expected) {
        return std::unexpected(!name ? name.error() : expected.error());
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    const auto* ground = world.try_get<const engine_api::CharacterGround>(*entity);
    if (ground == nullptr) {
        return fail(args, "`" + *name + "` has no CharacterStepping");
    }
    if (ground->grounded != *expected) {
        return fail(args, "`" + *name + "` grounded is " + (ground->grounded ? "true" : "false") + ", expected " +
                              (*expected ? "true" : "false"));
    }
    return CommandOutcome::proceed();
}

void register_rollback_state(World& world) {
    using engine_api::register_rollback_component;
    engine_api::register_net_state<engine_api::CharacterStepping>(world);
    engine_api::register_net_state<engine_api::CharacterGround>(world);
    engine_api::register_net_state<engine_api::Intangible>(world);
    register_rollback_component<engine_api::RetiredEntity>(world, "physics.retired");
    register_rollback_component<engine_api::PhysicsVelocitySet>(world, "physics.velocity_set");
    register_rollback_component<engine_api::PhysicsVelocityChange>(world, "physics.velocity_change");
    register_rollback_component<engine_api::PhysicsTeleport>(world, "physics.teleport");
    register_rollback_component<engine_api::RemovePhysicsBody>(world, "physics.remove_request");
    register_rollback_component<engine_api::RemoveNetEntity>(world, "physics.remove_net_request");
}

void install_once(engine_api::App& app) {
    using engine_api::Schedule;
    using engine_api::system_desc;
    engine_api::add_physics_contract(app);
    World& world = app.world();
    world.init_resource<PhysicsScene>();
    world.init_resource<engine_api::ActiveMapZones>();
    world.insert_resource(physics_caster());
    world.insert_resource(lag_caster());
    world.init_resource<PoseHistory>();
    register_rollback_state(world);

    app.add_system(Schedule::FixedUpdate, system_desc(std::string(physics_lifecycle_system), &run_lifecycle,
                                                      {std::string(engine_core::command_script_set), "input.actions"},
                                                      {std::string(engine_api::map_zone_set)}));
    app.add_system(Schedule::FixedUpdate, system_desc(std::string(physics_zones_system), &apply_map_zones,
                                                      {std::string(engine_api::map_zone_set)},
                                                      {std::string(engine_api::physics_control_set)}));
    app.add_system(Schedule::FixedUpdate, system_desc(std::string(physics_step_system), &run_physics_step,
                                                      {std::string(engine_api::physics_control_set)}));
    register_physics_commands(app);
    register_query_commands(app);
}

}  // namespace

std::expected<void, CommandError> spawn_physics_box(World& world, const CommandArgs& args, const std::string& name,
                                                    Vec3 position, float size) {
    const auto spawned = spawn(world, args, name, PhysicsBody::dynamic_cube(size), {.translation = position});
    if (!spawned) {
        return std::unexpected(spawned.error());
    }
    return {};
}

void register_physics_commands(engine_api::App& app) {
    using engine_api::register_command;
    register_command(app, "physics.spawn_box", "physics.spawn_box <name> <x> <y> <z> <size>", &spawn_box_command);
    register_command(app, "physics.spawn_wall", "physics.spawn_wall <name> <x> <y> <z> <size_x> <size_y> <size_z>",
                     &spawn_wall_command);
    register_command(app, "physics.spawn_ramp",
                     "physics.spawn_ramp <name> <x> <y> <z> <size_x> <size_y> <size_z> <degrees>", &spawn_ramp_command);
    register_command(app, "physics.spawn_character",
                     "physics.spawn_character <name> <x> <y> <z> <half_height> <radius>", &spawn_character_command);
    register_command(app, "physics.set_velocity", "physics.set_velocity <name> <vx> <vy> <vz>", &set_velocity_command);
    register_command(app, "physics.teleport", "physics.teleport <name> <x> <y> <z>", &teleport_command);
    register_command(app, "physics.push", "physics.push <name> <vx> <vy> <vz>", &push_command);
    register_command(app, "physics.set_intangible", "physics.set_intangible <name> <0|1>", &set_intangible_command);
    register_command(app, "physics.remove", "physics.remove <name>", &remove_command);
    register_command(app, "physics.reset", "physics.reset", &reset_command);
    register_command(app, "physics.set_stepping", "physics.set_stepping <name> <step_height> <slope_degrees>",
                     &set_stepping_command);
    register_command(app, "assert.velocity", "assert.velocity <name> <vx> <vy> <vz> <tolerance>",
                     &assert_velocity_command);
    register_command(app, "assert.grounded", "assert.grounded <name> <true|false>", &assert_grounded_command);
}

void install_physics_app(engine_api::App& app) {
    app.install("engine.physics_app", &install_once);
}

void add_body_mesh(engine_api::World& world, engine_api::Entity entity, const PhysicsBody& body) {
    namespace assets = engine_assets;
    const auto& shape = body.shape;
    std::shared_ptr<const assets::MeshAsset> mesh;
    switch (shape.type) {
        case engine_api::PhysicsShapeType::Cuboid:
            mesh =
                assets::box_mesh(shape.half_extents.x * 2.0F, shape.half_extents.y * 2.0F, shape.half_extents.z * 2.0F);
            break;
        case engine_api::PhysicsShapeType::Ball:
            mesh = assets::sphere_mesh(shape.radius);
            break;
        case engine_api::PhysicsShapeType::Capsule:
            mesh = assets::capsule_mesh(shape.half_height, shape.radius);
            break;
    }
    world.add<assets::MeshRenderer>(
        entity, assets::MeshRenderer{.mesh = std::move(mesh), .material = assets::plain_material(0.85F, 0.35F, 0.25F)});
}

}  // namespace retreat::engine_physics_app
