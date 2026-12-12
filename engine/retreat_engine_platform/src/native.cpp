// The native platform: process arguments, files, an SDL3 window (or none, `--headless`), the frame loop. One of the
// two files with target-specific code (the other is web.cpp); CMake compiles this one for native presets.
#define SDL_MAIN_HANDLED  // the app's own `main` runs; SDL_SetMainReady() tells SDL so
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <system_error>
#include <thread>

#include "bridge.hpp"
#include "host.hpp"
#include "retreat_engine_core/launch_options.hpp"
#include "retreat_engine_platform/platform.hpp"
#include "retreat_engine_platform/render_host.hpp"
#include "retreat_engine_platform/snapshot.hpp"

namespace retreat::engine_platform {

// There is no page: nothing is ever asked of the bridge natively.
std::optional<BridgeRequest> bridge_take_request() {
    return std::nullopt;
}
void bridge_reply(std::uint32_t /*id*/, bool /*ok*/, std::string_view /*text*/) {}
void bridge_publish_status(std::string_view /*json*/) {}

std::expected<void, std::string> store_snapshot(std::string_view name, std::span<const std::uint8_t> png) {
    const auto file = snapshot_file_name(name);
    if (!file) {
        return std::unexpected(file.error());
    }
    const std::filesystem::path path(*file);
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        return std::unexpected("cannot create the folder " + path.parent_path().string() + ": " + error.message());
    }
    // A temporary file, then a rename: a reader never sees half a PNG.
    std::filesystem::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary);
        out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));  // NOLINT
        if (!out) {
            return std::unexpected("cannot write " + temporary.string());
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        return std::unexpected("cannot move " + temporary.string() + " to " + path.string() + ": " + error.message());
    }
    return {};
}

namespace {

using Clock = std::chrono::steady_clock;

int fail(int code, const std::string& message) {
    std::println(stderr, "{}", message);
    return code;
}

// What the native build does not have yet: tasks of the migration plan bring them, and until then a launch that asks
// for one stops with the reason instead of running something else.
std::optional<std::string> unsupported_option(const engine_core::LaunchOptions& options) {
    if (options.net.mode != engine_core::NetLaunch::Mode::Off || options.bots || options.web ||
        options.server_offer_file) {
        return "networking options (--server, --connect, --bots, --serve-web, --server-offer-file) are not in the "
               "C++ engine yet (migration task N1); run without them";
    }
    return std::nullopt;
}

std::unique_ptr<engine_gpu::GpuDevice> create_device(const engine_core::LaunchOptions& options, SDL_Window* window,
                                                     std::string& failure) {
    engine_gpu::DeviceRequest request;
    request.software = options.software_renderer;
    request.surface.width = default_render_width;
    request.surface.height = default_render_height;
    if (window != nullptr) {
        const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
        request.surface.native_window = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
        request.surface.native_instance =
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
    }
    std::unique_ptr<engine_gpu::GpuDevice> device;
    // Natively the device is ready when this returns.
    engine_gpu::create_webgpu_device(request, [&](std::unique_ptr<engine_gpu::GpuDevice> created, std::string why) {
        device = std::move(created);
        failure = std::move(why);
    });
    return device;
}

}  // namespace

int launch(int argc, char** argv, std::string_view window_title, AddGamePlugins add_game_plugins) {
    const auto options = engine_core::LaunchOptions::from_main_args(argc, argv);
    if (!options) {
        return fail(2, "launch: " + options.error().message);
    }
    if (const auto unsupported = unsupported_option(*options)) {
        return fail(2, "launch: " + *unsupported);
    }
    std::optional<ScriptSource> script;
    if (options->commands_file) {
        // The name stays exactly as the user wrote it, so `file:line:` messages match the browser's.
        std::ifstream in(*options->commands_file, std::ios::binary);
        if (!in) {
            return fail(1, "launch: cannot read the command script `" + *options->commands_file +
                               "`; check the path given to --commands (relative paths start at the working folder)");
        }
        script =
            ScriptSource{.name = *options->commands_file,
                         .text = std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())};
    }

    // A window only when a person watches; a script or a server runs headless.
    SDL_Window* window = nullptr;
    if (!options->headless) {
        SDL_SetMainReady();
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            return fail(1, std::string("launch: SDL_Init failed: ") + SDL_GetError());
        }
        const std::string title(window_title);
        window = SDL_CreateWindow(title.c_str(), static_cast<int>(default_render_width),
                                  static_cast<int>(default_render_height), SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (window == nullptr) {
            const std::string why = SDL_GetError();
            SDL_Quit();
            return fail(1, "launch: SDL_CreateWindow failed: " + why);
        }
    }
    // Order of destruction: the Host (its App owns the GPU device) before the window, then SDL.
    int code = 0;
    {
        std::unique_ptr<engine_gpu::GpuDevice> device;
        std::string device_failure;
        if (!options->no_render) {
            device = create_device(*options, window, device_failure);
            if (device == nullptr) {
                code = fail(1, "launch: no GPU device: " + device_failure);
            }
        }
        if (code == 0) {
            auto host =
                Host::create(*options, std::move(script), std::move(device), window != nullptr, add_game_plugins);
            if (!host) {
                code = fail(1, "launch: " + host.error());
            } else {
                const auto wait = engine_core::LaunchOptions::headless_frame_wait(options->commands_file.has_value(),
                                                                                  options->real_time);
                auto previous = Clock::now();
                bool first = true;
                try {
                    while (!(*host)->exit_code()) {
                        bool window_closed = false;
                        for (SDL_Event event{}; SDL_PollEvent(&event);) {
                            window_closed = window_closed || event.type == SDL_EVENT_QUIT;
                        }
                        if (window_closed) {
                            break;
                        }
                        const auto now = Clock::now();
                        const auto delta =
                            first ? 0 : std::chrono::duration_cast<std::chrono::nanoseconds>(now - previous).count();
                        first = false;
                        previous = now;
                        (*host)->frame(delta);
                        if (options->headless && wait.count() > 0) {
                            std::this_thread::sleep_for(wait);
                        }
                    }
                    code = (*host)->exit_code().value_or(0);
                } catch (const std::exception& error) {
                    code = fail(1, std::string("launch: the app stopped on an internal error: ") + error.what());
                }
            }
        }
    }
    if (window != nullptr) {
        SDL_DestroyWindow(window);
        SDL_Quit();
    }
    return code;
}

}  // namespace retreat::engine_platform
