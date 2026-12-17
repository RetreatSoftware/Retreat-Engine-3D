// The Host builds a ready-to-run App from launch options and runs its frames. It has no target-specific code: the
// platform files (native.cpp, web.cpp) create the window or canvas and the GPU device, call `Host::create`, then call
// `frame` once per display frame. Tests build a Host the same way (headless, no device), so the whole launch path
// except windows and canvases is covered by native tests. No process-global state: several Hosts may live in one
// process (bot clients, later).
#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_assets/asset_server.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/asset_source.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/launch_options.hpp"
#include "retreat_engine_gpu/gpu_device.hpp"
#include "retreat_engine_platform/platform.hpp"

namespace retreat::engine_platform {

// A command script already read: where it came from (shown in `file:line:` messages, exactly as the user wrote the
// path) and its text.
struct ScriptSource {
    std::string name;
    std::string text;
    // Starts every echoed log line of the app, the start-up ones too (a bot's `bot{n=3}: `).
    std::string log_prefix = {};
};

class Host {
public:
    // Installs, in this order: the engine commands, the render host (taking `device`, null for none), input, audio
    // (with `assets`, null for none; silent under `sound_muted` options or without a window or canvas), the launch
    // script, the game's plugins. Starts the app (finish + Startup). The error says what failed.
    [[nodiscard]] static std::expected<std::unique_ptr<Host>, std::string> create(
        const engine_core::LaunchOptions& options, std::optional<ScriptSource> script,
        std::unique_ptr<engine_gpu::GpuDevice> device, bool presents, AddGamePlugins add_game_plugins,
        std::unique_ptr<engine_core::AssetSource> assets = nullptr,
        std::unique_ptr<engine_assets::AssetBackend> backend = nullptr);

    // One display frame: serves one bridge request, runs the app's frame with the real time since the last frame
    // (0 for the first), settles the bridge request and publishes the script status when it changed.
    void frame(engine_api::DurationNs real_delta_ns);

    // For the platform: input events, pointer facts and the cursor request live in the World.
    [[nodiscard]] engine_api::World& world() {
        return app_.world();
    }

    // Set once the app asked to exit (`quit`, a failed script natively) with the process exit code.
    [[nodiscard]] std::optional<int> exit_code();

    [[nodiscard]] engine_api::App& app() {
        return app_;
    }

private:
    [[nodiscard]] static std::expected<std::unique_ptr<Host>, std::string> create_unchecked(
        const engine_core::LaunchOptions& options, std::optional<ScriptSource> script,
        std::unique_ptr<engine_gpu::GpuDevice> device, bool presents, AddGamePlugins add_game_plugins,
        std::unique_ptr<engine_core::AssetSource> assets, std::unique_ptr<engine_assets::AssetBackend> backend);

    Host() : runner_(app_) {}

    void serve_bridge_request();
    void settle_bridge_request(engine_api::DurationNs real_delta_ns);

    engine_api::App app_;
    engine_core::AppRunner runner_;
    // The bridge command that started pending work and has not been answered yet.
    std::optional<std::uint32_t> waiting_request_;
    // How long it has waited without progress: the same timeout as a script line's.
    engine_core::WaitFrames bridge_wait_;
    std::uint64_t bridge_progress_seen_ = 0;
    std::string published_status_;
};

}  // namespace retreat::engine_platform
