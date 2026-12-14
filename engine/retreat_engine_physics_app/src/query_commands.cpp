// Casts, `state.hash` and navigation as commands (the Rust ids, arguments and messages).
#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "internal.hpp"
#include "retreat_coresdk_math/vec2.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/lag_compensation.hpp"
#include "retreat_engine_api/number_text.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_nav/nav_boxes.hpp"
#include "retreat_engine_nav/nav_grid.hpp"
#include "vec_text.hpp"

namespace retreat::engine_physics_app {
namespace {

using coresdk_math::Vec3;
using engine_api::CastHit;
using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::display_number;
using engine_api::PhysicsShape;
using engine_api::World;

// How close a hit's distance must be to the expected one in the assert commands.
constexpr float assert_distance_tolerance = 0.05F;
// The agent `nav.path` plans for (a human).
constexpr float nav_agent_height = 1.8F;
constexpr float nav_step_height = 0.35F;

[[nodiscard]] std::unexpected<CommandError> fail(const CommandArgs& args, const std::string& message) {
    return std::unexpected(args.failure(message));
}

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

// Seven numbers from `first` on: origin, direction, maximum distance.
[[nodiscard]] std::expected<engine_api::RayCast, CommandError> parse_ray(const CommandArgs& args, std::size_t first) {
    const auto v = numbers<7>(args, first, {"ox", "oy", "oz", "dx", "dy", "dz", "max"});
    if (!v) {
        return std::unexpected(v.error());
    }
    return engine_api::RayCast{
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
    if (hit->name != *name || !(std::fabs(hit->distance - *distance) <= assert_distance_tolerance)) {
        return fail(args, "the cast hit `" + hit->name + "` at " + display_number(hit->distance) + ", expected `" +
                              *name + "` at " + display_number(*distance));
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
    const auto hit = engine_api::cast_ray(world, *cast);
    engine_core::log_info(world, hit ? "raycast hit `" + hit->name + "` at " + display_number(hit->distance) +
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
    return check_hit(args, engine_api::cast_ray(world, *cast));
}

CommandResult assert_ray_miss_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(7); !count) {
        return std::unexpected(count.error());
    }
    const auto cast = parse_ray(args, 0);
    if (!cast) {
        return std::unexpected(cast.error());
    }
    if (const auto hit = engine_api::cast_ray(world, *cast)) {
        return fail(args, "the ray hit `" + hit->name + "` at " + display_number(hit->distance) + ", expected nothing");
    }
    return CommandOutcome::proceed();
}

CommandResult assert_lag_ray_hit_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(9); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto view_tick = args.parse<double>(1, "view_tick");
    const auto cast = parse_ray(args, 2);
    if (!name || !view_tick || !cast) {
        return std::unexpected(!name ? name.error() : (!view_tick ? view_tick.error() : cast.error()));
    }
    const auto hit = engine_api::cast_ray_at(world, *cast, *view_tick);
    if (!hit) {
        return fail(args, "the ray hit nothing, expected `" + *name + "`");
    }
    if (hit->name != *name) {
        return fail(args, "the ray hit `" + hit->name + "`, expected `" + *name + "`");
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
    return check_hit(args, engine_api::cast_shape(world, {.shape = PhysicsShape::ball(*radius),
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
    for (const CastHit& hit : engine_api::cast_arc(world, {.origin = {(*v)[0], (*v)[1], (*v)[2]},
                                                           .forward = {(*v)[3], (*v)[4], (*v)[5]},
                                                           .up = {0.0F, 1.0F, 0.0F},
                                                           .arc_degrees = (*v)[6],
                                                           .reach = (*v)[7],
                                                           .radius = (*v)[8],
                                                           .rays = *rays})) {
        actual += (actual.empty() ? "" : ",") + hit.name;
    }
    if (actual.empty()) {
        actual = "none";
    }
    if (actual != *expected) {
        return fail(args, "the swing touched " + actual + ", expected " + *expected);
    }
    return CommandOutcome::proceed();
}

[[nodiscard]] std::string format_hash(std::uint64_t value) {
    std::array<char, 16> digits{};
    const auto result = std::to_chars(digits.data(), digits.data() + digits.size(), value, 16);
    const std::string hex(digits.data(), result.ptr);
    return "0x" + std::string(16 - hex.size(), '0') + hex;
}

[[nodiscard]] std::optional<std::uint64_t> parse_hash(std::string_view text) {
    if (text.starts_with("0x")) {
        text.remove_prefix(2);
    }
    std::uint64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (text.empty() || result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

CommandResult state_hash_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const StateHash hash = compute_state_hash(world);
    engine_core::log_info(
        world, "state.hash = " + format_hash(hash.value) + " (" + std::to_string(hash.bodies) + " rigid bodies)");
    return CommandOutcome::proceed();
}

CommandResult assert_state_hash_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto text = args.parse<std::string>(0, "hash");
    if (!text) {
        return std::unexpected(text.error());
    }
    const auto expected = parse_hash(*text);
    if (!expected) {
        return fail(args, "`" + *text + "` is not a state hash; copy the value `state.hash` prints (0x...)");
    }
    const StateHash actual = compute_state_hash(world);
    if (actual.value != *expected) {
        return fail(args, "state hash is " + format_hash(actual.value) + ", expected " + format_hash(*expected) + " (" +
                              std::to_string(actual.bodies) +
                              " rigid bodies): the simulation differs from the recorded run");
    }
    return CommandOutcome::proceed();
}

struct GridQuestion {
    engine_nav::NavGrid grid;
    Vec3 from;
    Vec3 to;
};

// The grid and the two points of a `nav.*` line.
[[nodiscard]] std::expected<GridQuestion, CommandError> grid_question(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(7); !count) {
        return std::unexpected(count.error());
    }
    const auto v = numbers<7>(args, 0, {"floor_y", "cell", "agent_radius", "from_x", "from_z", "to_x", "to_z"});
    if (!v) {
        return std::unexpected(v.error());
    }
    const float floor_y = (*v)[0];
    const auto boxes = engine_nav::nav_boxes_from_world(world);
    if (boxes.empty()) {
        return fail(args, "the world has no fixed boxes to plan on");
    }
    coresdk_math::Vec2 low{boxes.front().min.x, boxes.front().min.z};
    coresdk_math::Vec2 high{boxes.front().max.x, boxes.front().max.z};
    for (const auto& box : boxes) {
        low = {coresdk_math::min_of(low.x, box.min.x), coresdk_math::min_of(low.y, box.min.z)};
        high = {coresdk_math::max_of(high.x, box.max.x), coresdk_math::max_of(high.y, box.max.z)};
    }
    auto grid = engine_nav::NavGrid::from_boxes({.min = low,
                                                 .max = high,
                                                 .cell = (*v)[1],
                                                 .floor_y = floor_y,
                                                 .agent_radius = (*v)[2],
                                                 .agent_height = nav_agent_height,
                                                 .step_height = nav_step_height},
                                                boxes);
    if (!grid) {
        return fail(args, grid.error().message);
    }
    return GridQuestion{
        .grid = std::move(*grid), .from = {(*v)[3], floor_y, (*v)[4]}, .to = {(*v)[5], floor_y, (*v)[6]}};
}

CommandResult nav_path_command(World& world, const CommandArgs& args) {
    const auto question = grid_question(world, args);
    if (!question) {
        return std::unexpected(question.error());
    }
    const auto path = question->grid.find_path(question->from, question->to);
    if (!path) {
        return fail(args, "no path from " + display(question->from) + " to " + display(question->to) +
                              " (an end may be inside a wall or outside the boxes)");
    }
    std::string points;
    for (const Vec3& point : *path) {
        points += " (" + engine_api::display_fixed(point.x, 2) + ", " + engine_api::display_fixed(point.z, 2) + ")";
    }
    engine_core::log_info(world, "nav-path" + points);
    return CommandOutcome::proceed();
}

CommandResult assert_nav_no_path_command(World& world, const CommandArgs& args) {
    const auto question = grid_question(world, args);
    if (!question) {
        return std::unexpected(question.error());
    }
    if (const auto path = question->grid.find_path(question->from, question->to)) {
        std::string points;
        for (const Vec3& point : *path) {
            points += (points.empty() ? "" : ", ") + display(point);
        }
        return fail(args, "expected no path, found [" + points + "]");
    }
    return CommandOutcome::proceed();
}

}  // namespace

void register_query_commands(engine_api::App& app) {
    using engine_api::register_command;
    register_command(app, "physics.raycast", "physics.raycast <ox> <oy> <oz> <dx> <dy> <dz> <max>", &raycast_command);
    engine_api::register_command(app, "assert.lag_ray_hit",
                                 "assert.lag_ray_hit <name> <view_tick> <ox> <oy> <oz> <dx> <dy> <dz> <max>",
                                 &assert_lag_ray_hit_command);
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
    register_command(app, "state.hash", "state.hash", &state_hash_command);
    register_command(app, "assert.state_hash", "assert.state_hash <hash>", &assert_state_hash_command);
    register_command(app, "nav.path", "nav.path <floor_y> <cell> <agent_radius> <from_x> <from_z> <to_x> <to_z>",
                     &nav_path_command);
    register_command(app, "assert.nav_no_path",
                     "assert.nav_no_path <floor_y> <cell> <agent_radius> <from_x> <from_z> <to_x> <to_z>",
                     &assert_nav_no_path_command);
}

}  // namespace retreat::engine_physics_app
