#include "host.hpp"

#include <exception>
#include <utility>

#include "bridge.hpp"
#include "network.hpp"
#include "retreat_engine_animation/animation.hpp"
#include "retreat_engine_api/art_zones.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_assets/asset_commands.hpp"
#include "retreat_engine_assets/fetch_backend.hpp"
#include "retreat_engine_assets/source_fetcher.hpp"
#include "retreat_engine_audio/audio.hpp"
#include "retreat_engine_core/app_exit.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/motion_record.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_core/platform_install.hpp"
#include "retreat_engine_core/script_status.hpp"
#include "retreat_engine_core/store_install.hpp"
#include "retreat_engine_core/view_install.hpp"
#include "retreat_engine_input/input.hpp"
#include "retreat_engine_netcore/commands.hpp"
#include "retreat_engine_platform/render_host.hpp"
#include "retreat_engine_ui/ui.hpp"
#include "retreat_engine_visuals/visuals.hpp"

namespace retreat::engine_platform {

namespace {

void hold_input_while_art_loads(engine_api::World& world) {
    world.resource<engine_input::InputGate>().hold_all = world.has_resource<engine_api::ArtLoadingHold>();
}

}  // namespace

std::expected<std::unique_ptr<Host>, std::string> Host::create(const engine_core::LaunchOptions& options,
                                                               std::optional<ScriptSource> script,
                                                               std::unique_ptr<engine_gpu::GpuDevice> device,
                                                               bool presents, AddGamePlugins add_game_plugins,
                                                               std::unique_ptr<engine_core::AssetSource> assets,
                                                               std::unique_ptr<engine_assets::AssetBackend> backend) {
    try {
        return create_unchecked(options, std::move(script), std::move(device), presents, add_game_plugins,
                                std::move(assets), std::move(backend));
    } catch (const std::exception& error) {
        // A start-up FatalError (duplicate command id, bad registration, a throwing Startup system) ends here with its
        // message instead of std::terminate.
        return std::unexpected(std::string("start-up failed: ") + error.what());
    }
}

std::expected<std::unique_ptr<Host>, std::string> Host::create_unchecked(
    const engine_core::LaunchOptions& options, std::optional<ScriptSource> script,
    std::unique_ptr<engine_gpu::GpuDevice> device, bool presents, AddGamePlugins add_game_plugins,
    std::unique_ptr<engine_core::AssetSource> assets, std::unique_ptr<engine_assets::AssetBackend> backend) {
    std::unique_ptr<Host> host(new Host());  // NOLINT(cppcoreguidelines-owning-memory): private constructor
    engine_api::App& app = host->app_;
    engine_core::install_engine_commands(app, options.seed);
    if (script.has_value()) {
        app.world().resource<engine_core::EngineLog>().echo_prefix = script->log_prefix;
    }
    engine_core::LaunchOptions launched = options;
    if (launched.modules.empty() && script.has_value()) {
        launched.modules = engine_core::modules_of_script(script->text);
    }
    app.insert_resource(std::move(launched));
    // Models and textures: the platform's loader thread; without one (the browser, tests) they are fetched through the
    // app's asset source, or read from the assets folder.
    if (backend == nullptr && assets != nullptr) {
        backend = std::make_unique<engine_assets::FetchingAssetBackend>(
            std::make_unique<engine_assets::SourceFetcher>(*assets));
    } else if (backend == nullptr) {
        backend = std::make_unique<engine_assets::SyncAssetBackend>(
            engine_assets::folder_reader(options.assets_folder.value_or("assets")));
    }
    engine_assets::install_asset_commands(app, std::move(backend), has_file_system);
    engine_animation::install_animation(app, !options.no_render);
    engine_core::install_view(app);
    engine_core::install_motion_record(app);
    // A machine that never draws loads no art; `--lean-scene` is the game's to read.
    if (device == nullptr) {
        app.insert_resource(engine_api::NothingDrawn{});
    }
    if (options.lean_scene) {
        app.insert_resource(engine_api::LeanScene{});
    }
    engine_visuals::install_visuals(app, device != nullptr);
    install_render_host(app, std::move(device), presents);
    install_perf(app);
    engine_input::install_input(app);
    // While a required art zone is not drawn yet, no input acts (the UI draws the loading screen).
    app.add_system(engine_api::Schedule::PreUpdate,
                   engine_api::system_desc("art_zone.hold_input", &hold_input_while_art_loads, {}, {},
                                           {std::string(engine_input::input_ui_gate_set)}));
    // A run nobody watches opens no sound device unless --sound asks for it.
    engine_audio::install_audio(app, options.sound_muted() || options.no_render || (!presents && !options.sound));
    app.world().resource<engine_core::Assets>().source = std::move(assets);
    engine_ui::install_ui(app, {.device = app.world().resource<RenderHost>().device.get(),
                                .width = default_render_width,
                                .height = default_render_height,
                                .draw_systems = {"render.draw_frame"}});
    const bool has_script = script.has_value();
    if (has_script) {
        engine_core::install_command_script(app, engine_core::CommandScript::from_text(script->name, script->text));
    }
    // After the script: under one, saves and records are in memory.
    engine_core::install_engine_saves(app);
    engine_core::install_engine_records(app, engine_core::record_location(options, has_file_system));
    // The net commands exist in every app; the network itself comes after the game, whose client commands it allows.
    engine_netcore::install_net_commands(app);
    engine_core::install_engine_platform(app);
    if (add_game_plugins != nullptr) {
        add_game_plugins(app);
    }
    if (const auto network = install_network(app, options); !network) {
        return std::unexpected(network.error());
    }
    // A script without --real-time runs exactly one tick per frame (deterministic); everything else follows the clock.
    const bool deterministic = has_script && !options.real_time;
    host->runner_.set_mode(deterministic ? engine_core::TimeMode::OneTickPerUpdate : engine_core::TimeMode::RealTime);
    // The Rust build's first scripted update starts the clock and runs no tick, on every target (same state, same
    // state.hash natively and in the browser).
    host->runner_.set_first_update_runs_no_tick(has_script);
    if (const auto started = host->runner_.start(); !started) {
        return std::unexpected("the app could not start: " + started.error().message);
    }
    return host;
}

void Host::serve_bridge_request() {
    if (waiting_request_.has_value()) {
        return;
    }
    const std::optional<BridgeRequest> request = bridge_take_request();
    if (!request) {
        return;
    }
    engine_api::World& world = app_.world();
    // A launch script owns the app; a command from the page would change what the script sees.
    if (const auto progress = engine_core::script_progress(world);
        progress && progress->kind == engine_core::ScriptProgress::Kind::Running) {
        bridge_reply(request->id, false,
                     "__retreat.command is refused while the launch script runs (wait for status().script to be "
                     "passed or failed)");
        return;
    }
    const auto result = engine_api::run_command_line(world, request->line);
    if (!result) {
        bridge_reply(request->id, false, result.error().message);
        return;
    }
    if (result->wait_frames > 0) {
        bridge_reply(request->id, false, "`wait` is a script command and has no meaning in __retreat.command");
        return;
    }
    waiting_request_ = request->id;
    bridge_wait_ = engine_core::WaitFrames();
    bridge_progress_seen_ = world.resource<engine_core::PendingCommandWork>().progress();
}

void Host::settle_bridge_request(engine_api::DurationNs real_delta_ns) {
    if (!waiting_request_.has_value()) {
        return;
    }
    auto& pending = app_.world().resource<engine_core::PendingCommandWork>();
    if (const auto failure = pending.take_failure()) {
        bridge_reply(*waiting_request_, false, *failure);
        waiting_request_.reset();
    } else if (!pending.is_busy()) {
        bridge_reply(*waiting_request_, true, "ok");
        waiting_request_.reset();
    } else {
        if (pending.progress() != bridge_progress_seen_) {
            bridge_progress_seen_ = pending.progress();
            bridge_wait_ = engine_core::WaitFrames();
        }
        bridge_wait_.frame(real_delta_ns);
        if (bridge_wait_.counted_ns() > engine_core::pending_work_timeout_ns) {
            // Abandoned, so the next command does not wait behind work that never finishes.
            pending.abandon();
            bridge_reply(*waiting_request_, false,
                         "the work this command started did not finish within 30 s without progress; " +
                             bridge_wait_.describe());
            waiting_request_.reset();
        }
    }
}

void Host::frame(engine_api::DurationNs real_delta_ns) {
    serve_bridge_request();
    runner_.update(real_delta_ns);
    settle_bridge_request(real_delta_ns);
    if (engine_core::platform_is_web) {
        const std::string status = engine_core::script_status_json(engine_core::script_progress(app_.world()));
        if (status != published_status_) {
            bridge_publish_status(status);
            published_status_ = status;
        }
    }
}

std::optional<int> Host::exit_code() {
    const auto* exit = app_.world().try_resource<engine_core::AppExitRequest>();
    if (exit != nullptr && exit->requested) {
        return exit->code;
    }
    return std::nullopt;
}

}  // namespace retreat::engine_platform
