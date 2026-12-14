// `visual.*` and their asserts: the same ids, arguments and messages as the Rust build.
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/float_text.hpp"
#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/visuals.hpp"

namespace retreat::engine_visuals {

using coresdk_math::Vec3;
using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::Entity;
using engine_api::World;

namespace {

struct Target {
    Entity entity{};
    std::string name;
};

/// The numbers from argument `first` on, `names` as the usage names them.
template <std::size_t N>
std::expected<std::array<float, N>, CommandError> numbers(const CommandArgs& args,
                                                          const std::array<std::string_view, N>& names,
                                                          std::size_t first = 1) {
    std::array<float, N> values{};
    for (std::size_t i = 0; i < N; ++i) {
        const auto value = args.parse<float>(first + i, names[i]);
        if (!value) {
            return std::unexpected(value.error());
        }
        values[i] = *value;
    }
    return values;
}

/// The one entity named by argument 0.
std::expected<Target, CommandError> target(World& world, const CommandArgs& args) {
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    return Target{.entity = *entity, .name = *name};
}

bool finite(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

std::string fixed3(float value) {
    return std::format("{:.3f}", value);
}

CommandResult set_color(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto color = numbers<3>(args, {"red", "green", "blue"});
    if (!color) {
        return std::unexpected(color.error());
    }
    if (!std::ranges::all_of(*color, [](float c) { return c >= 0.0F && c <= 1.0F; })) {
        return std::unexpected(args.failure("colors are between 0 and 1"));
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    world.add<engine_api::EntityColor>(found->entity,
                                       engine_api::EntityColor{.color = {(*color)[0], (*color)[1], (*color)[2]}});
    return CommandOutcome::proceed();
}

CommandResult set_color_flat(World& world, const CommandArgs& args) {
    auto done = set_color(world, args);
    if (!done) {
        return done;
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    world.add<engine_api::EntityColorFlat>(found->entity);
    return done;
}

/// `visual.hit_flash <name>`, `visual.hide <name>`, `visual.show <name>`.
template <void (*Apply)(World&, Entity)>
CommandResult one_name(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    Apply(world, found->entity);
    return CommandOutcome::proceed();
}

void start_flash(World& world, Entity entity) {
    world.add<engine_api::HitFlash>(entity, engine_api::HitFlash{});
}
void hide(World& world, Entity entity) {
    world.add<engine_api::HideVisuals>(entity);
}
void show(World& world, Entity entity) {
    world.remove<engine_api::HideVisuals>(entity);
}

CommandResult assert_hit_flash(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::string>(1, "red|white|none");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    if (*expected != "red" && *expected != "white" && *expected != "none") {
        return std::unexpected(args.failure("the flash is red, white or none"));
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    const std::string shown = flash_shown(world, found->entity);
    if (shown != *expected) {
        return std::unexpected(args.failure("`" + found->name + "` is drawn " + shown + ", not " + *expected));
    }
    return CommandOutcome::proceed();
}

CommandResult set_sphere(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(6); !count) {
        return std::unexpected(count.error());
    }
    const auto v = numbers<5>(args, {"radius", "r", "g", "b", "glow"});
    if (!v) {
        return std::unexpected(v.error());
    }
    const auto [radius, red, green, blue, glow] = *v;
    if (!(std::isfinite(radius) && radius > 0.0F && std::isfinite(glow) && glow >= 0.0F)) {
        return std::unexpected(args.failure("the radius is positive and the glow not negative"));
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    world.add<engine_api::SphereVisual>(
        found->entity, engine_api::SphereVisual{.radius = radius, .color = {red, green, blue}, .glow = glow});
    return CommandOutcome::proceed();
}

CommandResult set_box(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(8); !count) {
        return std::unexpected(count.error());
    }
    const auto v = numbers<7>(args, {"width", "height", "depth", "r", "g", "b", "glow"});
    if (!v) {
        return std::unexpected(v.error());
    }
    const auto [width, height, depth, red, green, blue, glow] = *v;
    const Vec3 size{width, height, depth};
    if (!(finite(size) && width > 0.0F && height > 0.0F && depth > 0.0F && std::isfinite(glow) && glow >= 0.0F)) {
        return std::unexpected(args.failure("the size is positive and the glow not negative"));
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    world.add<engine_api::BoxVisual>(found->entity,
                                     engine_api::BoxVisual{.size = size, .color = {red, green, blue}, .glow = glow});
    return CommandOutcome::proceed();
}

/// Adds `visual` to the named entity once it validates.
template <class V>
CommandResult add_validated(World& world, const CommandArgs& args, const V& visual) {
    if (const auto valid = visual.validate(); !valid) {
        return std::unexpected(args.failure(valid.error()));
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    world.add<V>(found->entity, visual);
    return CommandOutcome::proceed();
}

CommandResult set_disc(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(7); !count) {
        return std::unexpected(count.error());
    }
    const auto v = numbers<6>(args, {"radius", "inner_radius", "r", "g", "b", "opacity"});
    if (!v) {
        return std::unexpected(v.error());
    }
    const auto [radius, inner, red, green, blue, opacity] = *v;
    return add_validated(world, args,
                         engine_api::DiscVisual{
                             .radius = radius, .inner_radius = inner, .color = {red, green, blue}, .opacity = opacity});
}

CommandResult set_ground_rect(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(7); !count) {
        return std::unexpected(count.error());
    }
    const auto v = numbers<6>(args, {"width", "length", "r", "g", "b", "opacity"});
    if (!v) {
        return std::unexpected(v.error());
    }
    const auto [width, length, red, green, blue, opacity] = *v;
    return add_validated(
        world, args,
        engine_api::GroundRectVisual{.size = {width, length}, .color = {red, green, blue}, .opacity = opacity});
}

CommandResult set_crystal(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(8); !count) {
        return std::unexpected(count.error());
    }
    const auto v = numbers<7>(args, {"width", "height", "depth", "r", "g", "b", "glow"});
    if (!v) {
        return std::unexpected(v.error());
    }
    const auto [width, height, depth, red, green, blue, glow] = *v;
    return add_validated(
        world, args,
        engine_api::CrystalVisual{.size = {width, height, depth}, .color = {red, green, blue}, .glow = glow});
}

/// The visual of `assert.disc` / `assert.ground_rect`: none when nothing has the name or it has none.
template <class V>
std::optional<V> visual_of(World& world, const std::string& name) {
    const auto entity = world.find_by_name(name);
    if (!entity) {
        return std::nullopt;
    }
    const V* visual = world.try_get<V>(*entity);
    return visual != nullptr ? std::optional<V>{*visual} : std::nullopt;
}

struct ShownOrGone {
    std::string name;
    bool shown = true;
};

std::expected<ShownOrGone, CommandError> shown_or_gone(const CommandArgs& args, const std::string& what) {
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto expected = args.parse<std::string>(1, "shown|gone");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    if (*expected != "shown" && *expected != "gone") {
        return std::unexpected(args.failure("the " + what + " is shown or gone"));
    }
    return ShownOrGone{.name = *name, .shown = *expected == "shown"};
}

CommandResult assert_disc(World& world, const CommandArgs& args) {
    if (args.count() < 2 || args.count() > 3) {
        return std::unexpected(args.failure("expected <name> <shown|gone> [radius]"));
    }
    const auto asked = shown_or_gone(args, "disc");
    if (!asked) {
        return std::unexpected(asked.error());
    }
    const auto disc = visual_of<engine_api::DiscVisual>(world, asked->name);
    const std::string quoted = "`" + asked->name + "`";
    if (!asked->shown) {
        if (disc) {
            return std::unexpected(args.failure(quoted + " still draws a disc"));
        }
        return CommandOutcome::proceed();
    }
    if (!disc) {
        return std::unexpected(args.failure(quoted + " draws no disc"));
    }
    if (args.count() == 3) {
        const auto radius = args.parse<float>(2, "radius");
        if (!radius) {
            return std::unexpected(radius.error());
        }
        if (std::abs(disc->radius - *radius) > 0.01F) {
            return std::unexpected(args.failure(quoted + "'s disc has radius " + fixed3(disc->radius) + ", not " +
                                                engine_api::float_text(*radius)));
        }
    }
    return CommandOutcome::proceed();
}

CommandResult assert_ground_rect(World& world, const CommandArgs& args) {
    if (args.count() != 2 && args.count() != 4) {
        return std::unexpected(args.failure("expected <name> <shown|gone> [width length]"));
    }
    const auto asked = shown_or_gone(args, "ground rectangle");
    if (!asked) {
        return std::unexpected(asked.error());
    }
    const auto rect = visual_of<engine_api::GroundRectVisual>(world, asked->name);
    const std::string quoted = "`" + asked->name + "`";
    if (!asked->shown) {
        if (rect) {
            return std::unexpected(args.failure(quoted + " still draws a ground rectangle"));
        }
        return CommandOutcome::proceed();
    }
    if (!rect) {
        return std::unexpected(args.failure(quoted + " draws no ground rectangle"));
    }
    if (args.count() == 4) {
        const auto wanted = numbers<2>(args, {"width", "length"}, 2);
        if (!wanted) {
            return std::unexpected(wanted.error());
        }
        const auto [width, length] = *wanted;
        if (std::max(std::abs(rect->size.x - width), std::abs(rect->size.y - length)) > 0.01F) {
            return std::unexpected(args.failure(quoted + "'s ground rectangle is " + fixed3(rect->size.x) + " x " +
                                                fixed3(rect->size.y) + ", not " + engine_api::float_text(width) +
                                                " x " + engine_api::float_text(length)));
        }
    }
    return CommandOutcome::proceed();
}

CommandResult material_glow(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto material = args.parse<std::string>(1, "material");
    if (!material) {
        return std::unexpected(material.error());
    }
    const auto factor = args.parse<float>(2, "factor");
    if (!factor) {
        return std::unexpected(factor.error());
    }
    if (!(std::isfinite(*factor) && *factor >= 0.0F)) {
        return std::unexpected(args.failure("the factor is 0 or more"));
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    const auto* old = world.try_get<const engine_api::MaterialGlow>(found->entity);
    engine_api::MaterialGlow glow = old != nullptr ? *old : engine_api::MaterialGlow{};
    std::erase_if(glow.factors, [&material](const auto& entry) { return entry.material == *material; });
    glow.factors.push_back({.material = *material, .factor = *factor});
    world.add<engine_api::MaterialGlow>(found->entity, std::move(glow));
    return CommandOutcome::proceed();
}

CommandResult assert_material_glow(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto material = args.parse<std::string>(1, "material");
    if (!material) {
        return std::unexpected(material.error());
    }
    const auto range = numbers<2>(args, {"min", "max"}, 2);
    if (!range) {
        return std::unexpected(range.error());
    }
    const auto found = target(world, args);
    if (!found) {
        return std::unexpected(found.error());
    }
    const std::vector<float> factors = glow_factors(world, found->entity, *material);
    if (factors.empty()) {
        return std::unexpected(
            args.failure("no part of `" + found->name + "` draws material `" + *material + "` with a glow yet"));
    }
    const auto [low, high] = *range;
    for (const float factor : factors) {
        if (!(factor >= low && factor <= high)) {
            return std::unexpected(args.failure("`" + found->name + "`'s `" + *material + "` glows at " +
                                                fixed3(factor) + ", not within " + engine_api::float_text(low) +
                                                " to " + engine_api::float_text(high)));
        }
    }
    return CommandOutcome::proceed();
}

CommandResult set_motion(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto v = numbers<3>(args, {"turn", "bob_height", "bob_seconds"});
    if (!v) {
        return std::unexpected(v.error());
    }
    const auto [turn, height, seconds] = *v;
    return add_validated(world, args,
                         engine_api::VisualMotion{.turn = turn, .bob_height = height, .bob_seconds = seconds});
}

CommandResult spawn_prop(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto place = numbers<3>(args, {"x", "y", "z"});
    if (!place) {
        return std::unexpected(place.error());
    }
    const auto [x, y, z] = *place;
    const Vec3 at{x, y, z};
    if (!finite(at)) {
        return std::unexpected(args.failure("the position is finite"));
    }
    if (const auto free = engine_api::ensure_name_is_free_for_command(world, args, *name); !free) {
        return std::unexpected(free.error());
    }
    const auto entity = world.spawn_named(*name);
    if (!entity) {
        return std::unexpected(args.failure(entity.error().message));
    }
    world.add<engine_api::Transform>(*entity, engine_api::Transform{.translation = at});
    // The synced pose of an entity without a body: a server replicates the prop, a client keeps it there.
    world.add<engine_api::NetPose>(*entity, engine_api::NetPose{.translation = at});
    return CommandOutcome::proceed();
}

}  // namespace

void register_visual_commands(engine_api::App& app) {
    const auto add = [&app](std::string_view id, std::string_view usage, engine_api::CommandHandler handler) {
        engine_api::register_command(app, id, usage, handler);
    };
    add("visual.set_color", "visual.set_color <name> <red> <green> <blue>", &set_color);
    add("visual.set_color_flat", "visual.set_color_flat <name> <red> <green> <blue>", &set_color_flat);
    add("visual.hit_flash", "visual.hit_flash <name>", &one_name<&start_flash>);
    add("assert.hit_flash", "assert.hit_flash <name> <red|white|none>", &assert_hit_flash);
    add("visual.set_sphere", "visual.set_sphere <name> <radius> <red> <green> <blue> <glow>", &set_sphere);
    add("visual.set_box", "visual.set_box <name> <width> <height> <depth> <red> <green> <blue> <glow>", &set_box);
    add("visual.set_disc", "visual.set_disc <name> <radius> <inner_radius> <red> <green> <blue> <opacity>", &set_disc);
    add("assert.disc", "assert.disc <name> <shown|gone> [radius]", &assert_disc);
    add("visual.set_crystal", "visual.set_crystal <name> <width> <height> <depth> <red> <green> <blue> <glow>",
        &set_crystal);
    add("visual.set_ground_rect", "visual.set_ground_rect <name> <width> <length> <red> <green> <blue> <opacity>",
        &set_ground_rect);
    add("assert.ground_rect", "assert.ground_rect <name> <shown|gone> [width length]", &assert_ground_rect);
    add("visual.material_glow", "visual.material_glow <name> <material> <factor>", &material_glow);
    add("assert.material_glow", "assert.material_glow <name> <material> <min> <max>", &assert_material_glow);
    add("visual.set_motion", "visual.set_motion <name> <turn> <bob_height> <bob_seconds>", &set_motion);
    add("visual.spawn_prop", "visual.spawn_prop <name> <x> <y> <z>", &spawn_prop);
    add("visual.hide", "visual.hide <name>", &one_name<&hide>);
    add("visual.show", "visual.show <name>", &one_name<&show>);
}

}  // namespace retreat::engine_visuals
