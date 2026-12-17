#include <cmath>
#include <expected>
#include <numbers>
#include <string>

#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/game_camera.hpp"
#include "retreat_engine_api/light.hpp"
#include "retreat_engine_api/scene_look.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/view_install.hpp"

namespace retreat::engine_core {

using coresdk_math::Vec3;
using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::DirectionalLight;
using engine_api::Entity;
using engine_api::GameCamera;
using engine_api::PointLight;
using engine_api::Transform;
using engine_api::World;

Vec3 orbit_position(Vec3 target, float azimuth_degrees, float elevation_degrees, float distance) {
    constexpr float radians = std::numbers::pi_v<float> / 180.0F;
    const float azimuth = azimuth_degrees * radians;
    const float elevation = elevation_degrees * radians;
    return target + (Vec3{std::sin(azimuth) * std::cos(elevation), std::sin(elevation),
                          std::cos(azimuth) * std::cos(elevation)} *
                     distance);
}

namespace {

// An invalid camera (edited directly) fails the script once. A resource.
struct CameraFailures {
    bool reported = false;
};

// Copies every camera into its Transform.
void sync_cameras(World& world) {
    std::string problem;
    world.for_each_unordered<const GameCamera>([&](Entity entity, const GameCamera& camera) {
        if (const auto checked = camera.validate(); !checked) {
            problem = "game camera `" + std::string(world.name_of(entity).value_or("")) + "`: " + checked.error();
            return;
        }
        world.add<Transform>(
            entity, Transform{.translation = camera.position,
                              .rotation = engine_api::look_rotation(camera.target - camera.position, camera.up)});
    });
    auto& failures = world.resource<CameraFailures>();
    if (!problem.empty() && !failures.reported) {
        failures.reported = true;
        log_error(world, problem);
        fail_running_script(world, problem);
    }
}

std::expected<Vec3, CommandError> read_vec3(const CommandArgs& args, std::size_t first) {
    const auto x = args.parse<float>(first, "x");
    const auto y = args.parse<float>(first + 1, "y");
    const auto z = args.parse<float>(first + 2, "z");
    for (const auto* value : {&x, &y, &z}) {
        if (!*value) {
            return std::unexpected(value->error());
        }
    }
    return Vec3{*x, *y, *z};
}

// The entity named by argument 0.
std::expected<Entity, CommandError> first_named(World& world, const CommandArgs& args) {
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    return engine_api::find_unique_entity_by_name(world, args, *name);
}

std::string quoted(const World& world, Entity entity) {
    return "`" + std::string(world.name_of(entity).value_or("")) + "`";
}

// Applies `change` to a copy of the camera named by argument 0, checks the copy, and only then stores it.
template <class Change>
CommandResult change_camera(World& world, const CommandArgs& args, Change change) {
    const auto entity = first_named(world, args);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    auto* camera = world.try_get<GameCamera>(*entity);
    if (camera == nullptr) {
        return std::unexpected(args.failure("entity " + quoted(world, *entity) +
                                            " is not a game camera (it has no GameCamera component)"));
    }
    GameCamera changed = *camera;
    change(changed);
    if (const auto checked = changed.validate(); !checked) {
        return std::unexpected(args.failure(checked.error()));
    }
    *camera = changed;
    return CommandOutcome::proceed();
}

CommandResult set_position_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto position = read_vec3(args, 1);
    if (!position) {
        return std::unexpected(position.error());
    }
    return change_camera(world, args, [&](GameCamera& camera) { camera.position = *position; });
}

CommandResult look_at_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto target = read_vec3(args, 1);
    if (!target) {
        return std::unexpected(target.error());
    }
    return change_camera(world, args, [&](GameCamera& camera) { camera.target = *target; });
}

CommandResult set_fov_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto degrees = args.parse<float>(1, "degrees");
    if (!degrees) {
        return std::unexpected(degrees.error());
    }
    return change_camera(world, args, [&](GameCamera& camera) { camera.projection.fov_degrees = *degrees; });
}

CommandResult view_entity_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(6); !count) {
        return std::unexpected(count.error());
    }
    const auto entity_name = args.parse<std::string>(1, "entity");
    if (!entity_name) {
        return std::unexpected(entity_name.error());
    }
    const auto azimuth = args.parse<float>(2, "azimuth_degrees");
    const auto elevation = args.parse<float>(3, "elevation_degrees");
    const auto distance = args.parse<float>(4, "distance");
    const auto height = args.parse<float>(5, "target_height");
    for (const auto* value : {&azimuth, &elevation, &distance, &height}) {
        if (!*value) {
            return std::unexpected(value->error());
        }
    }
    if (!(std::isfinite(*azimuth) && std::isfinite(*elevation) && std::isfinite(*height)) ||
        !(std::isfinite(*distance) && *distance > 0.0F)) {
        return std::unexpected(args.failure("the angles and height must be finite and the distance positive"));
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *entity_name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    const auto* place = world.try_get<const Transform>(*entity);
    if (place == nullptr) {
        return std::unexpected(args.failure("`" + *entity_name + "` has no place (no Transform)"));
    }
    const Vec3 target = place->translation + Vec3{0.0F, *height, 0.0F};
    const Vec3 position = orbit_position(target, *azimuth, *elevation, *distance);
    return change_camera(world, args, [&](GameCamera& camera) {
        camera.position = position;
        camera.target = target;
    });
}

// The camera named by argument 0, as an entity.
std::expected<Entity, CommandError> camera_entity(World& world, const CommandArgs& args) {
    const auto entity = first_named(world, args);
    if (entity && world.try_get<GameCamera>(*entity) == nullptr) {
        return std::unexpected(args.failure("entity " + quoted(world, *entity) +
                                            " is not a game camera (it has no GameCamera component)"));
    }
    return entity;
}

// ---- lights ----

std::expected<Vec3, CommandError> read_color(const CommandArgs& args, std::size_t first) {
    const auto color = read_vec3(args, first);
    if (color) {
        for (const float channel : {color->x, color->y, color->z}) {
            if (!(channel >= 0.0F && channel <= 1.0F)) {
                return std::unexpected(args.failure("a color channel must be between 0 and 1"));
            }
        }
    }
    return color;
}

std::expected<float, CommandError> read_amount(const CommandArgs& args, std::size_t index, const char* label) {
    const auto value = args.parse<float>(index, label);
    if (value && !(std::isfinite(*value) && *value >= 0.0F)) {
        return std::unexpected(args.failure(std::string(label) + " must be a finite number of 0 or more"));
    }
    return value;
}

// A named entity at the position in arguments 1-3.
std::expected<Entity, CommandError> spawn_light(World& world, const CommandArgs& args, Transform& place) {
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto at = read_vec3(args, 1);
    if (!at) {
        return std::unexpected(at.error());
    }
    if (const auto free = engine_api::ensure_name_is_free_for_command(world, args, *name); !free) {
        return std::unexpected(free.error());
    }
    const auto entity = world.spawn_named(*name);
    if (!entity) {
        return std::unexpected(args.failure("`" + *name + "` is not a usable name"));
    }
    place.translation = *at;
    return *entity;
}

CommandResult spawn_sun_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(5); !count) {
        return std::unexpected(count.error());
    }
    const auto lux = read_amount(args, 4, "illuminance");
    if (!lux) {
        return std::unexpected(lux.error());
    }
    Transform place;
    const auto entity = spawn_light(world, args, place);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    place.rotation = engine_api::look_rotation(-place.translation, {0.0F, 1.0F, 0.0F});
    world.add<Transform>(*entity, place);
    world.add<DirectionalLight>(*entity, DirectionalLight{.illuminance = *lux});
    return CommandOutcome::proceed();
}

CommandResult spawn_point_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(6); !count) {
        return std::unexpected(count.error());
    }
    const auto lumens = read_amount(args, 4, "lumens");
    if (!lumens) {
        return std::unexpected(lumens.error());
    }
    const auto range = read_amount(args, 5, "range");
    if (!range) {
        return std::unexpected(range.error());
    }
    Transform place;
    const auto entity = spawn_light(world, args, place);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    world.add<Transform>(*entity, place);
    world.add<PointLight>(*entity, PointLight{.intensity = *lumens, .range = *range});
    return CommandOutcome::proceed();
}

// Runs `on_sun` or `on_point` on the light named by argument 0.
template <class OnSun, class OnPoint>
CommandResult change_light(World& world, const CommandArgs& args, OnSun on_sun, OnPoint on_point) {
    const auto entity = first_named(world, args);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    if (auto* sun = world.try_get<DirectionalLight>(*entity)) {
        on_sun(*sun);
    } else if (auto* point = world.try_get<PointLight>(*entity)) {
        on_point(*point);
    } else {
        return std::unexpected(args.failure("entity " + quoted(world, *entity) + " is not a light"));
    }
    return CommandOutcome::proceed();
}

CommandResult set_color_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto color = read_color(args, 1);
    if (!color) {
        return std::unexpected(color.error());
    }
    return change_light(
        world, args, [&](DirectionalLight& light) { light.color = *color; },
        [&](PointLight& light) { light.color = *color; });
}

CommandResult set_intensity_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto value = read_amount(args, 1, "value");
    if (!value) {
        return std::unexpected(value.error());
    }
    return change_light(
        world, args, [&](DirectionalLight& light) { light.illuminance = *value; },
        [&](PointLight& light) { light.intensity = *value; });
}

CommandResult set_shadows_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto mode = args.parse<std::string>(1, "on|off");
    if (!mode) {
        return std::unexpected(mode.error());
    }
    if (*mode != "on" && *mode != "off") {
        return std::unexpected(args.failure("expected `on` or `off`, got `" + *mode + "`"));
    }
    const bool on = *mode == "on";
    return change_light(
        world, args, [on](DirectionalLight& light) { light.shadows = on; },
        [on](PointLight& light) { light.shadows = on; });
}

CommandResult remove_light_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto entity = first_named(world, args);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    if (!world.has<DirectionalLight>(*entity) && !world.has<PointLight>(*entity)) {
        return std::unexpected(args.failure("entity " + quoted(world, *entity) + " is not a light"));
    }
    world.despawn(*entity);
    return CommandOutcome::proceed();
}

CommandResult set_ambient_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto color = read_color(args, 0);
    if (!color) {
        return std::unexpected(color.error());
    }
    const auto brightness = read_amount(args, 3, "brightness");
    if (!brightness) {
        return std::unexpected(brightness.error());
    }
    world.resource<engine_api::GlobalAmbientLight>() = {.color = *color, .brightness = *brightness};
    return CommandOutcome::proceed();
}

// ---- the look of a camera's view ----

CommandResult set_fog_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(6); !count) {
        return std::unexpected(count.error());
    }
    const auto color = read_color(args, 1);
    if (!color) {
        return std::unexpected(color.error());
    }
    const auto start = read_amount(args, 4, "start");
    if (!start) {
        return std::unexpected(start.error());
    }
    const auto end = read_amount(args, 5, "end");
    if (!end) {
        return std::unexpected(end.error());
    }
    if (!(*end > *start)) {
        return std::unexpected(args.failure("the fog's end must be farther than its start"));
    }
    const auto camera = camera_entity(world, args);
    if (!camera) {
        return std::unexpected(camera.error());
    }
    world.add<engine_api::DistanceFog>(*camera, engine_api::DistanceFog{.color = *color, .start = *start, .end = *end});
    return CommandOutcome::proceed();
}

CommandResult clear_fog_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto camera = camera_entity(world, args);
    if (!camera) {
        return std::unexpected(camera.error());
    }
    world.remove<engine_api::DistanceFog>(*camera);
    return CommandOutcome::proceed();
}

CommandResult set_grading_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto exposure = args.parse<float>(1, "exposure");
    if (!exposure) {
        return std::unexpected(exposure.error());
    }
    if (!std::isfinite(*exposure)) {
        return std::unexpected(args.failure("exposure must be a finite number of stops"));
    }
    const auto saturation = read_amount(args, 2, "post_saturation");
    if (!saturation) {
        return std::unexpected(saturation.error());
    }
    const auto camera = camera_entity(world, args);
    if (!camera) {
        return std::unexpected(camera.error());
    }
    world.add<engine_api::ColorGrading>(
        *camera, engine_api::ColorGrading{.exposure = *exposure, .post_saturation = *saturation});
    return CommandOutcome::proceed();
}

void install_once(engine_api::App& app) {
    using engine_api::register_command;
    app.world().init_resource<engine_api::GlobalAmbientLight>();
    app.world().init_resource<engine_api::ClearColor>();
    register_command(app, "camera.set_fog", "camera.set_fog <name> <r> <g> <b> <start> <end>", &set_fog_command);
    register_command(app, "camera.clear_fog", "camera.clear_fog <name>", &clear_fog_command);
    register_command(app, "camera.set_grading", "camera.set_grading <name> <exposure> <post_saturation>",
                     &set_grading_command);
    app.world().init_resource<CameraFailures>();
    register_command(app, "camera.set_position", "camera.set_position <name> <x> <y> <z>", &set_position_command);
    register_command(app, "camera.look_at", "camera.look_at <name> <x> <y> <z>", &look_at_command);
    register_command(app, "camera.view_entity",
                     "camera.view_entity <name> <entity> <azimuth_degrees> <elevation_degrees> <distance> "
                     "<target_height>",
                     &view_entity_command);
    register_command(app, "camera.set_fov", "camera.set_fov <name> <degrees>", &set_fov_command);
    register_command(app, "light.spawn_sun", "light.spawn_sun <name> <x> <y> <z> <illuminance>", &spawn_sun_command);
    register_command(app, "light.spawn_point", "light.spawn_point <name> <x> <y> <z> <lumens> <range>",
                     &spawn_point_command);
    register_command(app, "light.set_color", "light.set_color <name> <r> <g> <b>", &set_color_command);
    register_command(app, "light.set_intensity", "light.set_intensity <name> <value>", &set_intensity_command);
    register_command(app, "light.set_shadows", "light.set_shadows <name> <on|off>", &set_shadows_command);
    register_command(app, "light.remove", "light.remove <name>", &remove_light_command);
    register_command(app, "light.set_ambient", "light.set_ambient <r> <g> <b> <brightness>", &set_ambient_command);
    app.add_system(engine_api::Schedule::PostUpdate,
                   engine_api::system_desc("camera.sync", &sync_cameras, {},
                                           {std::string(engine_api::transform_propagate_set)}, {}));
    install_render_smoothing(app);
}

}  // namespace

void install_view(engine_api::App& app) {
    app.install("engine.view", &install_once);
}

}  // namespace retreat::engine_core
