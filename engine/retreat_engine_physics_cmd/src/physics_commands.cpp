#include "retreat_engine_physics_cmd/physics_commands.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_physics/finite.hpp"
#include "retreat_engine_physics/query.hpp"

namespace retreat::engine_physics_cmd {
namespace {

using coresdk_math::Vec3;
using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::World;
using engine_physics::BodyDesc;
using engine_physics::BodyKey;
using engine_physics::BodyKind;
using engine_physics::CastHit;
using engine_physics::is_finite;
using engine_physics::Shape;

// How close a hit's distance must be to the expected one in the assert commands.
constexpr float assert_distance_tolerance = 0.05F;

// A float as Rust's `{}` prints it: shortest round-trip digits, never an exponent.
[[nodiscard]] std::string display(float value) {
    if (std::isnan(value)) {
        return "NaN";
    }
    if (std::isinf(value)) {
        return value < 0.0F ? "-inf" : "inf";
    }
    std::array<char, 400> text{};
    const auto result = std::to_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed);
    return {text.data(), result.ptr};
}

[[nodiscard]] std::string display(Vec3 v) {
    return "[" + display(v.x) + ", " + display(v.y) + ", " + display(v.z) + "]";
}

[[nodiscard]] std::unexpected<CommandError> fail(const CommandArgs& args, const std::string& message) {
    return std::unexpected(args.failure(message));
}

[[nodiscard]] engine_physics::World& physics_of(World& world) {
    return world.resource<PhysicsScene>().world;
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

[[nodiscard]] CommandResult add_body(World& world, const CommandArgs& args, const BodyDesc& desc) {
    const std::string name = desc.key.text();
    if (!is_finite(desc.position) || !engine_physics::is_valid(desc.shape)) {
        return fail(args, "sizes must be greater than 0 and every number finite");
    }
    const auto added = physics_of(world).add(desc);
    if (added) {
        return CommandOutcome::proceed();
    }
    if (added.error() == engine_physics::PhysicsError::DuplicateKey) {
        return fail(args, "an entity is already named `" + name + "`; choose another name");
    }
    return fail(args, engine_physics::describe(added.error()));
}

// `physics.spawn_box <name> <x> <y> <z> <size>`
CommandResult spawn_box_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(5); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto v = numbers<4>(args, 1, {"x", "y", "z", "size"});
    if (!name || !v) {
        return std::unexpected(!name ? name.error() : v.error());
    }
    const float size = (*v)[3];
    if (!(size > 0.0F)) {
        return fail(args, "<size> must be greater than 0, got " + display(size));
    }
    const float half = size / 2.0F;
    return add_body(world, args,
                    {.key = BodyKey(*name),
                     .kind = BodyKind::Dynamic,
                     .shape = Shape::cuboid({half, half, half}),
                     .shape_offset = {},
                     .position = {(*v)[0], (*v)[1], (*v)[2]},
                     .rotation = {}});
}

// `physics.spawn_wall <name> <x> <y> <z> <size_x> <size_y> <size_z>`
CommandResult spawn_wall_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(7); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto v = numbers<6>(args, 1, {"x", "y", "z", "size_x", "size_y", "size_z"});
    if (!name || !v) {
        return std::unexpected(!name ? name.error() : v.error());
    }
    const Shape shape = Shape::cuboid({(*v)[3] / 2.0F, (*v)[4] / 2.0F, (*v)[5] / 2.0F});
    return add_body(world, args,
                    {.key = BodyKey(*name),
                     .kind = BodyKind::Fixed,
                     .shape = shape,
                     .shape_offset = {},
                     .position = {(*v)[0], (*v)[1], (*v)[2]},
                     .rotation = {}});
}

// `physics.spawn_character <name> <x> <y> <z> <half_height> <radius>`
CommandResult spawn_character_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(6); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto v = numbers<5>(args, 1, {"x", "y", "z", "half_height", "radius"});
    if (!name || !v) {
        return std::unexpected(!name ? name.error() : v.error());
    }
    const Shape shape = Shape::capsule((*v)[3], (*v)[4]);
    if (!((*v)[3] > 0.0F)) {
        return fail(args, "sizes must be greater than 0 and every number finite");
    }
    return add_body(world, args,
                    {.key = BodyKey(*name),
                     .kind = BodyKind::Character,
                     .shape = shape,
                     .shape_offset = {},
                     .position = {(*v)[0], (*v)[1], (*v)[2]},
                     .rotation = {}});
}

[[nodiscard]] std::expected<engine_physics::BodyId, CommandError> body_named(World& world, const CommandArgs& args,
                                                                             const std::string& name) {
    const auto id = physics_of(world).bodies().find(BodyKey(name));
    if (!id) {
        return fail(args, "no entity is named `" + name + "`");
    }
    return *id;
}

// `physics.set_velocity <name> <vx> <vy> <vz>`
CommandResult set_velocity_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto v = numbers<3>(args, 1, {"vx", "vy", "vz"});
    if (!name || !v) {
        return std::unexpected(!name ? name.error() : v.error());
    }
    const Vec3 velocity{(*v)[0], (*v)[1], (*v)[2]};
    if (!is_finite(velocity)) {
        return fail(args, "the velocity must be finite, got " + display(velocity));
    }
    const auto id = body_named(world, args, *name);
    if (!id) {
        return std::unexpected(id.error());
    }
    // A fixed body takes the line and does not move, as in the Rust build.
    if (id->is_static()) {
        return CommandOutcome::proceed();
    }
    if (const auto set = physics_of(world).set_linear_velocity(*id, velocity); !set) {
        return fail(args, engine_physics::describe(set.error()));
    }
    return CommandOutcome::proceed();
}

// `physics.set_intangible <name> <0|1>`
CommandResult set_intangible_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto on = args.parse<std::uint8_t>(1, "on");
    if (!name || !on) {
        return std::unexpected(!name ? name.error() : on.error());
    }
    const auto id = body_named(world, args, *name);
    if (!id) {
        return std::unexpected(id.error());
    }
    if (const auto set = physics_of(world).set_intangible(*id, *on != 0); !set) {
        return fail(args, engine_physics::describe(set.error()));
    }
    return CommandOutcome::proceed();
}

// Seven numbers from `first` on: origin, direction, maximum distance.
[[nodiscard]] std::expected<engine_physics::RayCast, CommandError> parse_ray(const CommandArgs& args,
                                                                             std::size_t first) {
    const auto v = numbers<7>(args, first, {"ox", "oy", "oz", "dx", "dy", "dz", "max"});
    if (!v) {
        return std::unexpected(v.error());
    }
    return engine_physics::RayCast{
        .origin = {(*v)[0], (*v)[1], (*v)[2]}, .direction = {(*v)[3], (*v)[4], (*v)[5]}, .max_distance = (*v)[6]};
}

// The check of `assert.ray_hit` and `assert.ball_cast_hit`: arguments 0 and 1 are the name and distance.
[[nodiscard]] CommandResult check_hit(const CommandArgs& args, const std::optional<CastHit>& hit) {
    const auto name = args.parse<std::string>(0, "name");
    const auto distance = args.parse<float>(1, "distance");
    if (!name || !distance) {
        return std::unexpected(!name ? name.error() : distance.error());
    }
    if (!hit) {
        return fail(args, "the cast hit nothing, expected `" + *name + "`");
    }
    if (hit->key.text() != *name || !(std::fabs(hit->distance - *distance) <= assert_distance_tolerance)) {
        return fail(args, "the cast hit `" + hit->key.text() + "` at " + display(hit->distance) + ", expected `" +
                              *name + "` at " + display(*distance));
    }
    return CommandOutcome::proceed();
}

// `physics.raycast <ox> <oy> <oz> <dx> <dy> <dz> <max>` (logs the hit)
CommandResult raycast_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(7); !count) {
        return std::unexpected(count.error());
    }
    const auto cast = parse_ray(args, 0);
    if (!cast) {
        return std::unexpected(cast.error());
    }
    const auto hit = engine_physics::cast_ray(physics_of(world).bodies(), *cast);
    engine_core::log_info(world, hit ? "raycast hit `" + hit->key.text() + "` at " + display(hit->distance) +
                                           " point " + display(hit->point) + " normal " + display(hit->normal)
                                     : std::string("raycast hit nothing"));
    return CommandOutcome::proceed();
}

CommandResult assert_ray_hit_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(9); !count) {
        return std::unexpected(count.error());
    }
    const auto cast = parse_ray(args, 2);
    if (!cast) {
        return std::unexpected(cast.error());
    }
    return check_hit(args, engine_physics::cast_ray(physics_of(world).bodies(), *cast));
}

CommandResult assert_ray_miss_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(7); !count) {
        return std::unexpected(count.error());
    }
    const auto cast = parse_ray(args, 0);
    if (!cast) {
        return std::unexpected(cast.error());
    }
    if (const auto hit = engine_physics::cast_ray(physics_of(world).bodies(), *cast)) {
        return fail(args, "the ray hit `" + hit->key.text() + "` at " + display(hit->distance) + ", expected nothing");
    }
    return CommandOutcome::proceed();
}

CommandResult assert_ball_cast_hit_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(10); !count) {
        return std::unexpected(count.error());
    }
    const auto radius = args.parse<float>(2, "radius");
    const auto ray = parse_ray(args, 3);
    if (!radius || !ray) {
        return std::unexpected(!radius ? radius.error() : ray.error());
    }
    return check_hit(args, engine_physics::cast_shape(physics_of(world).bodies(), {.shape = Shape::ball(*radius),
                                                                                   .origin = ray->origin,
                                                                                   .rotation = {},
                                                                                   .direction = ray->direction,
                                                                                   .max_distance = ray->max_distance}));
}

// `assert.arc_hits <names|none> <ox> <oy> <oz> <fx> <fy> <fz> <arc_degrees> <reach> <radius> <rays>`: a level
// swing at the present.
CommandResult assert_arc_hits_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(11); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::string>(0, "names");
    const auto v = numbers<9>(args, 1, {"ox", "oy", "oz", "fx", "fy", "fz", "arc_degrees", "reach", "radius"});
    const auto rays = args.parse<std::uint32_t>(10, "rays");
    if (!expected || !v || !rays) {
        return std::unexpected(!expected ? expected.error() : (!v ? v.error() : rays.error()));
    }
    std::string actual;
    for (const CastHit& hit :
         engine_physics::cast_arc(physics_of(world).bodies(), {.origin = {(*v)[0], (*v)[1], (*v)[2]},
                                                               .forward = {(*v)[3], (*v)[4], (*v)[5]},
                                                               .up = {0.0F, 1.0F, 0.0F},
                                                               .arc_degrees = (*v)[6],
                                                               .reach = (*v)[7],
                                                               .radius = (*v)[8],
                                                               .rays = *rays})) {
        actual += (actual.empty() ? "" : ",") + hit.key.text();
    }
    if (actual.empty()) {
        actual = "none";
    }
    if (actual != *expected) {
        return fail(args, "the swing touched " + actual + ", expected " + *expected);
    }
    return CommandOutcome::proceed();
}

void step_physics(World& world) {
    if (const auto stepped = physics_of(world).step(); !stepped) {
        engine_core::log_error(world, stepped.error().message);
        engine_core::fail_running_script(world, stepped.error().message);
    }
}

void install_once(engine_api::App& app) {
    app.world().init_resource<PhysicsScene>();
    app.add_system(
        engine_api::Schedule::FixedUpdate,
        engine_api::system_desc("physics.step", &step_physics, {std::string(engine_core::command_script_set)}));
    using engine_api::register_command;
    register_command(app, "physics.spawn_box", "physics.spawn_box <name> <x> <y> <z> <size>", &spawn_box_command);
    register_command(app, "physics.spawn_wall", "physics.spawn_wall <name> <x> <y> <z> <size_x> <size_y> <size_z>",
                     &spawn_wall_command);
    register_command(app, "physics.spawn_character",
                     "physics.spawn_character <name> <x> <y> <z> <half_height> <radius>", &spawn_character_command);
    register_command(app, "physics.set_velocity", "physics.set_velocity <name> <vx> <vy> <vz>", &set_velocity_command);
    register_command(app, "physics.set_intangible", "physics.set_intangible <name> <0|1>", &set_intangible_command);
    register_command(app, "physics.raycast", "physics.raycast <ox> <oy> <oz> <dx> <dy> <dz> <max>", &raycast_command);
    register_command(app, "assert.ray_hit", "assert.ray_hit <name> <distance> <ox> <oy> <oz> <dx> <dy> <dz> <max>",
                     &assert_ray_hit_command);
    register_command(app, "assert.ray_miss", "assert.ray_miss <ox> <oy> <oz> <dx> <dy> <dz> <max>",
                     &assert_ray_miss_command);
    register_command(app, "assert.ball_cast_hit",
                     "assert.ball_cast_hit <name> <distance> <radius> <ox> <oy> <oz> <dx> <dy> <dz> <max>",
                     &assert_ball_cast_hit_command);
    register_command(app, "assert.arc_hits",
                     "assert.arc_hits <names|none> <ox> <oy> <oz> <fx> <fy> <fz> <arc_degrees> <reach> <radius> <rays>",
                     &assert_arc_hits_command);
}

}  // namespace

void install_physics_commands(engine_api::App& app) {
    app.install("engine.physics_commands", &install_once);
}

}  // namespace retreat::engine_physics_cmd
