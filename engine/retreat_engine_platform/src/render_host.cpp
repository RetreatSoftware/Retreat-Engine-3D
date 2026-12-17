#include "retreat_engine_platform/render_host.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <tuple>
#include <utility>

#include "retreat_engine_api/character_visual.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/drawn.hpp"
#include "retreat_engine_api/game_camera.hpp"
#include "retreat_engine_api/light.hpp"
#include "retreat_engine_api/scene_look.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/app_exit.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_gpu/image.hpp"
#include "retreat_engine_gpu/png.hpp"
#include "retreat_engine_platform/platform.hpp"
#include "retreat_engine_platform/snapshot.hpp"
#include "retreat_engine_ui/ui.hpp"
#include "shader_host.hpp"

namespace retreat::engine_platform {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::World;

namespace {

// How far the test cube turns per fixed tick (radians): a function of simulation time only.
constexpr float cube_turn_per_tick = 0.03F;

// `render.clear_color <r> <g> <b>` (sRGB 0-1).
CommandResult clear_color_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto red = args.parse<float>(0, "r");
    const auto green = args.parse<float>(1, "g");
    const auto blue = args.parse<float>(2, "b");
    for (const auto* channel : {&red, &green, &blue}) {
        if (!*channel) {
            return std::unexpected(channel->error());
        }
        if (!(**channel >= 0.0F && **channel <= 1.0F)) {
            return std::unexpected(
                args.failure("a color channel must be between 0 and 1, got " + std::to_string(**channel)));
        }
    }
    world.resource<engine_api::ClearColor>().color = {*red, *green, *blue};
    return CommandOutcome::proceed();
}

// `render.test_cube <on|off>` and `render.test_scene <on|off>`.
CommandResult switch_setting(World& world, const CommandArgs& args, bool RenderSettings::* setting) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto mode = args.parse<std::string>(0, "on|off");
    if (!mode) {
        return std::unexpected(mode.error());
    }
    if (*mode != "on" && *mode != "off") {
        return std::unexpected(args.failure("expected `on` or `off`, got `" + *mode + "`"));
    }
    world.resource<RenderSettings>().*setting = *mode == "on";
    return CommandOutcome::proceed();
}

CommandResult test_cube_command(World& world, const CommandArgs& args) {
    return switch_setting(world, args, &RenderSettings::cube_shown);
}

CommandResult test_scene_command(World& world, const CommandArgs& args) {
    return switch_setting(world, args, &RenderSettings::field_shown);
}

// `render.test_instances <count>`.
CommandResult test_instances_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto instances = args.parse<std::uint32_t>(0, "count");
    if (!instances) {
        return std::unexpected(instances.error());
    }
    if (*instances > engine_render::max_test_instances) {
        return std::unexpected(args.failure("at most " + std::to_string(engine_render::max_test_instances) +
                                            " instances, got " + std::to_string(*instances)));
    }
    world.resource<RenderSettings>().instances = *instances;
    return CommandOutcome::proceed();
}

// `render.resize <width> <height>`: what a window resize does, for scripts.
CommandResult resize_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto width = args.parse<std::uint32_t>(0, "width");
    const auto height = args.parse<std::uint32_t>(1, "height");
    for (const auto* side : {&width, &height}) {
        if (!*side) {
            return std::unexpected(side->error());
        }
        if (**side < 1 || **side > 4096) {
            return std::unexpected(args.failure("a side must be between 1 and 4096, got " + std::to_string(**side)));
        }
    }
    resize_render(world, *width, *height);
    // Without a window the render size is the view's size; with one the UI follows the window (lay_out_to_window).
    if (!world.resource<const RenderHost>().presents) {
        engine_ui::set_ui_viewport(world, *width, *height);
    }
    return CommandOutcome::proceed();
}

coresdk_math::Vec3 linear_of(coresdk_math::Vec3 srgb, float scale) {
    return coresdk_math::Vec3{engine_gpu::srgb_to_linear(srgb.x), engine_gpu::srgb_to_linear(srgb.y),
                              engine_gpu::srgb_to_linear(srgb.z)} *
           scale;
}

// Entities with a `T` and a GlobalTransform, by name, so a picture does not depend on the order they were made in
// (unnamed ones keep storage order).
template <typename T>
std::vector<std::pair<std::string_view, engine_api::Entity>> by_name(World& world) {
    std::vector<std::pair<std::string_view, engine_api::Entity>> found;
    world.for_each_unordered<T>([&](engine_api::Entity entity, const T&) {
        found.emplace_back(world.name_of(entity).value_or(std::string_view()), entity);
    });
    std::ranges::stable_sort(found, {}, [](const auto& one) { return one.first; });
    return found;
}

engine_render::SceneLights lights_of(World& world, engine_api::DrawnCache& drawn_cache) {
    engine_render::SceneLights lights;
    const auto& ambient = world.resource<const engine_api::GlobalAmbientLight>();
    lights.ambient = linear_of(ambient.color, ambient.brightness);
    for (const auto& [name, entity] : by_name<engine_api::DirectionalLight>(world)) {
        if (!engine_api::is_drawn(world, entity, drawn_cache)) {
            continue;
        }
        const auto& sun = world.get<const engine_api::DirectionalLight>(entity);
        const auto* placed = world.try_get<const engine_api::GlobalTransform>(entity);
        // The light shines along -Z, so the sun is towards +Z.
        coresdk_math::Vec3 back{0.0F, 0.0F, 1.0F};
        if (placed != nullptr) {
            back = {placed->linear.row0.z, placed->linear.row1.z, placed->linear.row2.z};
        }
        const float length = std::sqrt(coresdk_math::dot(back, back));
        if (length > 0.0F) {
            lights.suns.push_back({.to_sun = back * (1.0F / length),
                                   .color = linear_of(sun.color, sun.illuminance),
                                   .shadows = sun.shadows,
                                   .depth_bias = sun.shadow_depth_bias,
                                   .normal_bias = sun.shadow_normal_bias});
        }
    }
    for (const auto& [name, entity] : by_name<engine_api::PointLight>(world)) {
        if (!engine_api::is_drawn(world, entity, drawn_cache)) {
            continue;
        }
        const auto& lamp = world.get<const engine_api::PointLight>(entity);
        const auto* placed = world.try_get<const engine_api::GlobalTransform>(entity);
        lights.lamps.push_back({.position = placed != nullptr ? placed->translation : coresdk_math::Vec3{},
                                .color = linear_of(lamp.color, lamp.intensity / (4.0F * std::numbers::pi_v<float>)),
                                .range = lamp.range,
                                .radius = lamp.radius,
                                .shadows = lamp.shadows,
                                .depth_bias = lamp.shadow_depth_bias,
                                .normal_bias = lamp.shadow_normal_bias,
                                .near_plane = lamp.shadow_near});
    }
    return lights;
}

// The camera as the renderer takes it, with the fog and grading of its entity.
engine_render::SceneCamera scene_camera(World& world, const engine_api::ActiveCamera& active) {
    const engine_api::GameCamera& game = *active.camera;
    engine_render::SceneCamera camera{
        .eye = game.position, .target = game.target, .up = game.up, .fov_y_degrees = game.projection.fov_degrees};
    if (const auto* fog = world.try_get<const engine_api::DistanceFog>(active.entity)) {
        camera.fog_color = linear_of(fog->color, 1.0F);
        camera.fog_alpha = fog->alpha;
        camera.fog_start = fog->start;
        camera.fog_end = fog->end;
    }
    if (const auto* grading = world.try_get<const engine_api::ColorGrading>(active.entity)) {
        camera.grading_exposure = grading->exposure;
        camera.post_saturation = grading->post_saturation;
    }
    return camera;
}

// The joint matrices of the skins drawn this frame: one palette per (skin, joints, placement), shared by the
// primitives of a mesh.
class Palettes {
public:
    std::shared_ptr<const engine_render::JointPalette> of(World& world, const engine_assets::SkinnedMesh& skinned,
                                                          engine_api::Entity placed,
                                                          const engine_api::GlobalTransform& at) {
        std::vector<std::uint32_t> joints;
        joints.reserve(skinned.joints.size());
        for (const engine_api::Entity joint : skinned.joints) {
            joints.push_back(joint.bits);
        }
        auto& palette = made_[{skinned.skin.get(), placed.bits, std::move(joints)}];
        if (palette == nullptr) {
            std::vector<engine_api::GlobalTransform> posed;
            posed.reserve(skinned.joints.size());
            for (const engine_api::Entity joint : skinned.joints) {
                const auto* transform =
                    world.is_alive(joint) ? world.try_get<engine_api::GlobalTransform>(joint) : nullptr;
                posed.push_back(transform != nullptr ? *transform : at);
            }
            palette = std::make_shared<const engine_render::JointPalette>(
                engine_render::joint_palette(at, posed, skinned.skin->inverse_bind));
        }
        return palette;
    }

private:
    // Looked up only: the order of its keys (entity bits, pointers) decides nothing.
    std::map<std::tuple<const engine_assets::ModelSkin*, std::uint32_t, std::vector<std::uint32_t>>,
             std::shared_ptr<const engine_render::JointPalette>>
        made_;
};

// What is drawn of the world's meshes.
std::vector<engine_render::SceneItem> mesh_items(World& world, engine_api::DrawnCache& drawn_cache) {
    std::vector<engine_render::SceneItem> items;
    std::vector<std::pair<std::string_view, engine_api::Entity>> drawables;
    world.for_each_unordered<engine_assets::MeshRenderer>(
        [&](engine_api::Entity entity, const engine_assets::MeshRenderer&) {
            drawables.emplace_back(world.name_of(entity).value_or(std::string_view()), entity);
        });
    // By name, so a picture does not depend on the order entities were made in (unnamed ones keep storage order).
    std::ranges::stable_sort(drawables, {}, [](const auto& drawable) { return drawable.first; });
    items.reserve(drawables.size());
    Palettes palettes;
    for (const auto& [name, entity] : drawables) {
        if (!engine_api::is_drawn(world, entity, drawn_cache)) {
            continue;
        }
        const auto& drawn = world.get<const engine_assets::MeshRenderer>(entity);
        // A skinned mesh is placed by its model's root, its own node plays no part (glTF).
        const engine_api::Entity placed = world.is_alive(drawn.placed_by) ? drawn.placed_by : entity;
        if (const auto* transform = world.try_get<engine_api::GlobalTransform>(placed)) {
            items.push_back({.mesh = drawn.mesh,
                             .material = drawn.material,
                             .transform = *transform,
                             .casts_shadow = drawn.casts_shadow,
                             .receives_shadow = drawn.receives_shadow,
                             .shader = drawn.shader});
            if (const auto* skinned = world.try_get<engine_assets::SkinnedMesh>(entity); skinned != nullptr) {
                items.back().joints = palettes.of(world, *skinned, placed, *transform);
            }
        }
    }
    return items;
}

// The world's meshes, seen by the first camera by name (none: nothing, as in the Rust build).
void add_world_meshes(World& world, RenderHost& host) {
    const engine_api::ActiveCamera active = engine_api::active_camera(world);
    if (active.camera == nullptr) {
        host.meshes->release_dead();
        return;
    }
    engine_api::DrawnCache drawn_cache;
    const std::vector<engine_render::SceneItem> items = mesh_items(world, drawn_cache);
    define_shaders(world, *host.meshes);
    host.meshes->add_to(*host.renderer, scene_camera(world, active), lights_of(world, drawn_cache), items,
                        shader_seconds(world));
}

void add_scene(World& world, RenderHost& host) {
    const auto& settings = world.resource<const RenderSettings>();
    const std::uint64_t tick = world.resource<const engine_api::FixedTime>().tick();
    const coresdk_math::Vec3 clear = world.resource<const engine_api::ClearColor>().color;
    host.renderer->set_clear_color(clear.x, clear.y, clear.z);
    // A proof scene replaces the world's picture while it is on.
    if (settings.cube_shown || settings.field_shown || settings.instances != 0) {
        host.scene->add_to(*host.renderer, {.cube = settings.cube_shown,
                                            .field = settings.field_shown,
                                            .instances = settings.instances,
                                            .angle = static_cast<float>(tick) * cube_turn_per_tick});
    } else {
        add_world_meshes(world, host);
    }
    engine_ui::draw_ui(world, *host.renderer);
}

// `render.benchmark <frames>`: draws the current picture `frames` times in a row and logs the wall time per frame.
// Natively it waits for the GPU to finish; a browser cannot wait, so there it is the CPU time of submitting.
CommandResult benchmark_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto frames = args.parse<std::uint32_t>(0, "frames");
    if (!frames) {
        return std::unexpected(frames.error());
    }
    if (*frames < 1 || *frames > 10000) {
        return std::unexpected(args.failure("frames must be between 1 and 10000, got " + std::to_string(*frames)));
    }
    auto& host = world.resource<RenderHost>();
    if (host.device == nullptr) {
        return std::unexpected(args.failure("this app draws nothing (--no-render)"));
    }
    const auto draw_one = [&world, &host] {
        add_scene(world, host);
        host.renderer->render_frame();
        host.device->end_frame();
    };
    // Why a wait failed (native only): a benchmark of frames the GPU never finished is not a result.
    std::string failed;
    const auto wait_for_gpu = [&host, &failed] {
        if (!engine_core::platform_is_web) {
            host.device->read_pixels(host.renderer->color(), [&failed](const engine_gpu::Pixels& pixels) {
                if (!pixels.error.empty()) {
                    failed = pixels.error;  // a later wait that succeeds does not clear it
                }
            });
        }
    };
    draw_one();  // pipelines and buffers are made before the clock starts
    wait_for_gpu();
    const auto start = std::chrono::steady_clock::now();
    for (std::uint32_t frame = 0; frame < *frames; ++frame) {
        draw_one();
    }
    wait_for_gpu();
    const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
    if (!failed.empty()) {
        return std::unexpected(args.failure(failed));
    }
    const engine_render::MeshSceneStats& stats = host.meshes->stats();
    engine_core::log_info(world, std::format("perf-render-benchmark frames={} ms_per_frame={:.3f} adapter={}", *frames,
                                             elapsed.count() / *frames, host.device->adapter_name()));
    engine_core::log_info(world, std::format("perf-draws visible={} draws={} casters={} caster_draws={}", stats.visible,
                                             stats.draws, stats.casters, stats.caster_draws));
    return CommandOutcome::proceed();
}

// The captured frame: encode, store, and give the script its wait back (or fail it with the reason).
void finish_snapshot(World& world, const ReadbackInbox::Entry& entry) {
    auto& pending = world.resource<engine_core::PendingCommandWork>();
    const std::string& name = entry.name;
    const engine_gpu::Pixels& pixels = entry.pixels;
    if (entry.epoch != pending.epoch()) {
        return;  // the wait for it timed out
    }
    if (!pixels.error.empty()) {
        pending.fail("snapshot `" + name + "`: " + pixels.error);
        return;
    }
    const std::vector<std::uint8_t> png = engine_gpu::encode_png(pixels);
    if (png.empty()) {
        pending.fail("snapshot `" + name + "`: the frame could not be encoded as a PNG (" +
                     std::to_string(pixels.width) + "x" + std::to_string(pixels.height) + " pixels read back)");
        return;
    }
    if (const auto stored = store_snapshot(name, png); !stored) {
        pending.fail("snapshot `" + name + "`: " + stored.error());
        return;
    }
    engine_core::log_info(world, "snapshot `" + name + "` stored");
    pending.finish();
}

void draw_frame(World& world) {
    auto& host = world.resource<RenderHost>();
    if (host.device == nullptr) {
        return;
    }
    auto& requests = world.resource<SnapshotRequests>();
    if (!host.presents && requests.pending.empty()) {
        return;
    }
    add_scene(world, host);
    host.renderer->render_frame();
    if (host.presents) {
        host.renderer->present();
    } else {
        host.device->end_frame();
    }
    // A GPU error (a lost device, a shader that does not compile, a validation failure) is never silent: it fails
    // the script, or ends an app that runs none.
    if (const std::string error = host.device->error(); !error.empty() && !host.error_reported) {
        host.error_reported = true;
        engine_core::fail_running_script(world, "gpu error: " + error);
        engine_core::log_error(world, "gpu error: " + error);
        engine_core::request_exit_failure(world);
    }
    // The callback runs now (native) or on a later frame (browser); it only parks the pixels (ReadbackInbox).
    const std::uint64_t epoch = world.resource<engine_core::PendingCommandWork>().epoch();
    for (std::string& name : std::exchange(requests.pending, {})) {
        host.device->read_pixels(host.renderer->color(),
                                 [inbox = host.inbox, epoch, name = std::move(name)](engine_gpu::Pixels pixels) {
                                     inbox->done.push_back({.name = name, .epoch = epoch, .pixels = std::move(pixels)});
                                 });
    }
}

void update_shader_materials(World& world) {
    if (auto& host = world.resource<RenderHost>(); host.meshes != nullptr) {
        update_shaders(world, *host.meshes);
    }
}

void finish_snapshots(World& world) {
    const auto done = std::exchange(world.resource<RenderHost>().inbox->done, {});
    for (const ReadbackInbox::Entry& entry : done) {
        finish_snapshot(world, entry);
    }
}

void install_once(engine_api::App& app, std::unique_ptr<engine_gpu::GpuDevice> device, bool presents) {
    World& world = app.world();
    RenderHost host;
    host.presents = presents;
    if (device != nullptr) {
        host.renderer = std::make_unique<engine_render::Renderer>(*device, default_render_width, default_render_height);
        host.scene = std::make_unique<engine_render::TestScene>(*device);
        host.meshes = std::make_unique<engine_render::MeshScene>(*device);
        world.init_resource<engine_assets::ShaderMaterialRegistry>();
        world.resource<engine_assets::ShaderMaterialRegistry>().draws = true;
        world.init_resource<ShaderWatch>();
    }
    host.device = std::move(device);
    world.insert_resource(std::move(host));
    world.init_resource<RenderSettings>();
    world.init_resource<engine_api::GlobalAmbientLight>();
    world.init_resource<engine_api::ClearColor>();
    install_snapshot_command(app);
    engine_api::register_command(app, "render.clear_color", "render.clear_color <r> <g> <b>", &clear_color_command);
    engine_api::register_command(app, "render.test_cube", "render.test_cube <on|off>", &test_cube_command);
    engine_api::register_command(app, "render.test_scene", "render.test_scene <on|off>", &test_scene_command);
    engine_api::register_command(app, "render.test_instances", "render.test_instances <count>",
                                 &test_instances_command);
    engine_api::register_command(app, "render.resize", "render.resize <width> <height>", &resize_command);
    engine_api::register_command(app, "render.benchmark", "render.benchmark <frames>", &benchmark_command);
    app.declare_set(
        engine_api::Schedule::PostUpdate,
        engine_api::set_desc(std::string(render_systems_set), {std::string(engine_api::transform_propagate_set)}));
    app.add_system(engine_api::Schedule::PostUpdate, engine_api::system_desc("render.draw_frame", &draw_frame, {}, {},
                                                                             {std::string(render_systems_set)}));
    app.add_system(engine_api::Schedule::PreUpdate,
                   engine_api::system_desc("render.finish_snapshots", &finish_snapshots));
    app.add_system(engine_api::Schedule::PreUpdate,
                   engine_api::system_desc("render.shader_materials", &update_shader_materials));
}

}  // namespace

std::size_t visible_mesh_count(engine_api::World& world) {
    auto& host = world.resource<RenderHost>();
    const engine_api::ActiveCamera active = engine_api::active_camera(world);
    if (host.meshes == nullptr || active.camera == nullptr) {
        return 0;
    }
    engine_api::DrawnCache drawn_cache;
    return host.meshes->count_visible(*host.renderer, scene_camera(world, active), mesh_items(world, drawn_cache));
}

void resize_render(engine_api::World& world, std::uint32_t width, std::uint32_t height) {
    if (auto& host = world.resource<RenderHost>(); host.renderer != nullptr) {
        host.renderer->resize(width, height);
    }
}

void install_render_host(engine_api::App& app, std::unique_ptr<engine_gpu::GpuDevice> device, bool presents) {
    app.install("engine.render_host", &install_once, std::move(device), presents);
}

}  // namespace retreat::engine_platform
