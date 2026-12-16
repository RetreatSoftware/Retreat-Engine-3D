// The native platform: process arguments, files, an SDL3 window (or none, `--headless`), the frame loop. One of the
// two files with target-specific code (the other is web.cpp); CMake compiles this one for native presets.
#define SDL_MAIN_HANDLED  // the app's own `main` runs; SDL_SetMainReady() tells SDL so
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <print>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "bridge.hpp"
#include "host.hpp"
#include "retreat_engine_assets/hot_reload.hpp"
#include "retreat_engine_core/launch_options.hpp"
#include "retreat_engine_input/input.hpp"
#include "retreat_engine_platform/crash_dump.hpp"
#include "retreat_engine_platform/platform.hpp"
#include "retreat_engine_platform/render_host.hpp"
#include "retreat_engine_platform/snapshot.hpp"
#include "sdl_input.hpp"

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

// Assets are files under `<root>/assets`, read at once. The root is RETREAT_ASSET_ROOT, else the executable's folder.
// SDL, the environment and asset paths are UTF-8; a path built from plain chars is read as the ANSI code page on
// Windows.
std::filesystem::path utf8_path(std::string_view text) {
    return {std::u8string(text.begin(), text.end())};
}

std::string utf8_text(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

std::unexpected<engine_core::AssetError> read_failed(std::string message) {
    return std::unexpected(
        engine_core::AssetError{.code = engine_core::AssetErrorCode::ReadFailed, .message = std::move(message)});
}

// `--assets`, else `assets` under RETREAT_ASSET_ROOT or the executable's folder.
std::filesystem::path asset_folder_of(const engine_core::LaunchOptions& options) {
    if (options.assets_folder) {
        return utf8_path(*options.assets_folder);
    }
    const char* root = SDL_getenv("RETREAT_ASSET_ROOT");
    const char* base = root != nullptr ? root : SDL_GetBasePath();
    return utf8_path(base != nullptr ? base : ".") / "assets";
}

class FileAssetSource final : public engine_core::AssetSource {
public:
    explicit FileAssetSource(std::filesystem::path folder) : folder_(std::move(folder)) {}

    std::shared_ptr<engine_core::AssetLoad> load(const engine_core::AssetLocation& location) override {
        auto load = std::make_shared<engine_core::AssetLoad>();
        const std::filesystem::path path =
            location.kind == engine_core::AssetLocation::Kind::AbsoluteFile
                ? utf8_path(location.path)
                : utf8_path(engine_core::asset_file_path(
                      utf8_text(folder_), utf8_text(engine_core::folder_beside(folder_, engine_core::licensed_folder)),
                      location.path));
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) {
            load->result = read_failed("cannot open " + utf8_text(path));
            std::error_code ignored;
            if (!std::filesystem::exists(path, ignored)) {
                load->result = std::unexpected(engine_core::AssetError{.code = engine_core::AssetErrorCode::NotFound,
                                                                       .message = "cannot open " + utf8_text(path)});
            }
            return load;
        }
        const std::streamoff size = in.tellg();
        std::vector<std::byte> bytes(size > 0 ? static_cast<std::size_t>(size) : 0U);
        in.seekg(0);
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));  // NOLINT
        if (size < 0 || !in) {
            load->result = read_failed("cannot read " + utf8_text(path));
            return load;
        }
        load->result = std::move(bytes);
        return load;
    }

private:
    std::filesystem::path folder_;
};

using Clock = std::chrono::steady_clock;

// Reads and imports on its own thread, so a large model never holds up a frame.
class WorkerAssetBackend : public engine_assets::AssetBackend {
public:
    explicit WorkerAssetBackend(std::string folder)
        : read_(engine_assets::folder_reader(std::move(folder))),
          thread_([this](const std::stop_token& stop) { work(stop); }) {}

    void start(engine_assets::AssetRequest request) override {
        {
            const std::scoped_lock lock(mutex_);
            requests_.push_back(std::move(request));
        }
        asked_.notify_one();
    }

    std::vector<engine_assets::AssetResult> poll() override {
        const std::scoped_lock lock(mutex_);
        return std::exchange(results_, {});
    }

private:
    void work(const std::stop_token& stop) {
        while (true) {
            engine_assets::AssetRequest request;
            {
                std::unique_lock lock(mutex_);
                if (!asked_.wait(lock, stop, [this] { return !requests_.empty(); })) {
                    return;
                }
                request = std::move(requests_.front());
                requests_.pop_front();
            }
            engine_assets::AssetResult result = engine_assets::load_asset(request, read_);
            const std::scoped_lock lock(mutex_);
            results_.push_back(std::move(result));
        }
    }

    engine_assets::FileReader read_;
    std::mutex mutex_;
    std::condition_variable_any asked_;
    std::deque<engine_assets::AssetRequest> requests_;
    std::vector<engine_assets::AssetResult> results_;
    // Last: stopped and joined before what it uses goes.
    std::jthread thread_;
};

int fail(int code, const std::string& message) {
    std::println(stderr, "{}", message);
    return code;
}

// What the native build does not have yet: tasks of the migration plan bring them, and until then a launch that asks
// for one stops with the reason instead of running something else.
std::optional<std::string> unsupported_option(const engine_core::LaunchOptions& options) {
    if (options.bots) {
        return "--bots is not in the C++ engine yet (migration task X1); run without it";
    }
    return std::nullopt;
}

// The window in pixels (on a scaled display more than the size it was asked for).
std::pair<std::uint32_t, std::uint32_t> pixel_size(SDL_Window* window) {
    int width = 0;
    int height = 0;
    if (!SDL_GetWindowSizeInPixels(window, &width, &height) || width <= 0 || height <= 0) {
        return {default_render_width, default_render_height};
    }
    return {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
}

std::unique_ptr<engine_gpu::GpuDevice> create_device(const engine_core::LaunchOptions& options, SDL_Window* window,
                                                     std::string& failure) {
    engine_gpu::DeviceRequest request;
    request.software = options.software_renderer;
    request.surface.width = default_render_width;
    request.surface.height = default_render_height;
    if (window != nullptr) {
        const auto [width, height] = pixel_size(window);
        request.surface.width = width;
        request.surface.height = height;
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
    install_crash_dumps();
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
            const std::filesystem::path folder = asset_folder_of(*options);
            auto host = Host::create(*options, std::move(script), std::move(device), window != nullptr,
                                     add_game_plugins, std::make_unique<FileAssetSource>(folder),
                                     std::make_unique<WorkerAssetBackend>(utf8_text(folder)));
            if (!host) {
                code = fail(1, "launch: " + host.error());
            } else {
                // Watched for hot reload (textures and material shaders).
                (*host)->app().world().insert_resource(engine_assets::AssetFolder{.path = utf8_text(folder)});
                const auto wait = engine_core::LaunchOptions::headless_frame_wait(options->commands_file.has_value(),
                                                                                  options->real_time);
                if (window != nullptr) {
                    const auto [width, height] = pixel_size(window);
                    resize_render((*host)->app().world(), width, height);
                    lay_out_to_window((*host)->app().world(), window);
                }
                auto previous = Clock::now();
                bool first = true;
                engine_api::World& world = (*host)->world();
                // Natively the window system grants every cursor lock: `locked` stays unknown.
                world.resource<engine_input::PointerFacts>().has_window = window != nullptr;
                try {
                    while (!(*host)->exit_code()) {
                        if (window != nullptr && poll_sdl_input(world)) {
                            break;
                        }
                        const auto now = Clock::now();
                        const auto delta =
                            first ? 0 : std::chrono::duration_cast<std::chrono::nanoseconds>(now - previous).count();
                        first = false;
                        previous = now;
                        (*host)->frame(delta);
                        if (window != nullptr) {
                            apply_cursor_request(world, window);
                            apply_text_input(world, window);
                        }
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
