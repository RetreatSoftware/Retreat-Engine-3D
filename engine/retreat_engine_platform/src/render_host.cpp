#include "retreat_engine_platform/render_host.hpp"

#include <string>
#include <utility>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_gpu/png.hpp"
#include "retreat_engine_platform/platform.hpp"
#include "retreat_engine_platform/snapshot.hpp"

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
    auto& settings = world.resource<RenderSettings>();
    settings.clear_r = *red;
    settings.clear_g = *green;
    settings.clear_b = *blue;
    return CommandOutcome::proceed();
}

// `render.test_cube <on|off>`.
CommandResult test_cube_command(World& world, const CommandArgs& args) {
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
    world.resource<RenderSettings>().cube_shown = *mode == "on";
    return CommandOutcome::proceed();
}

// The captured frame: encode, store, and give the script its wait back (or fail it with the reason).
void finish_snapshot(World& world, const std::string& name, const engine_gpu::Pixels& pixels) {
    auto& pending = world.resource<engine_core::PendingCommandWork>();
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
    const auto& settings = world.resource<const RenderSettings>();
    const std::uint64_t tick = world.resource<const engine_api::FixedTime>().tick();
    host.renderer->render({.clear_r = settings.clear_r,
                           .clear_g = settings.clear_g,
                           .clear_b = settings.clear_b,
                           .cube_shown = settings.cube_shown,
                           .cube_angle = static_cast<float>(tick) * cube_turn_per_tick});
    if (host.presents) {
        host.device->present(host.renderer->color());
    }
    // A GPU error (a shader that does not compile, a validation failure) fails the script instead of drawing nothing.
    if (const std::string error = host.device->error(); !error.empty() && !host.error_reported) {
        host.error_reported = true;
        engine_core::fail_running_script(world, "gpu error: " + error);
        engine_core::log_error(world, "gpu error: " + error);
    }
    // The callback runs now (native) or on a later frame (browser); it only parks the pixels (ReadbackInbox).
    for (std::string& name : std::exchange(requests.pending, {})) {
        host.device->read_pixels(host.renderer->color(),
                                 [inbox = host.inbox, name = std::move(name)](engine_gpu::Pixels pixels) {
                                     inbox->done.emplace_back(name, std::move(pixels));
                                 });
    }
}

void finish_snapshots(World& world) {
    auto done = std::exchange(world.resource<RenderHost>().inbox->done, {});
    for (const auto& [name, pixels] : done) {
        finish_snapshot(world, name, pixels);
    }
}

void install_once(engine_api::App& app, std::unique_ptr<engine_gpu::GpuDevice> device, bool presents) {
    World& world = app.world();
    RenderHost host;
    host.presents = presents;
    if (device != nullptr) {
        host.renderer = std::make_unique<FrameRenderer>(*device, default_render_width, default_render_height);
    }
    host.device = std::move(device);
    world.insert_resource(std::move(host));
    world.init_resource<RenderSettings>();
    install_snapshot_command(app);
    engine_api::register_command(app, "render.clear_color", "render.clear_color <r> <g> <b>", &clear_color_command);
    engine_api::register_command(app, "render.test_cube", "render.test_cube <on|off>", &test_cube_command);
    app.declare_set(engine_api::Schedule::PostUpdate, engine_api::set_desc(std::string(render_systems_set)));
    app.add_system(engine_api::Schedule::PostUpdate, engine_api::system_desc("render.draw_frame", &draw_frame, {}, {},
                                                                             {std::string(render_systems_set)}));
    app.add_system(engine_api::Schedule::PreUpdate,
                   engine_api::system_desc("render.finish_snapshots", &finish_snapshots));
}

}  // namespace

void install_render_host(engine_api::App& app, std::unique_ptr<engine_gpu::GpuDevice> device, bool presents) {
    app.install("engine.render_host", &install_once, std::move(device), presents);
}

}  // namespace retreat::engine_platform
