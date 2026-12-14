// The browser platform: the page URL, the script fetched over HTTP, the page's canvas, the browser's frame loop and
// the bridge to the page's JavaScript (`window.__retreat`, web/index_cpp.html). One of the two files with
// target-specific code (the other is native.cpp); CMake compiles this one for web presets.
//
// Startup is asynchronous and runs in this order, because the browser gives no blocking calls:
//   1. read the URL query -> LaunchOptions (a bad query fails at once),
//   2. fetch the script (if `?commands=`) and `retreat-server.json` (unless `?connect=`) and create the GPU device,
//   3. when all are there: build the App (Host::create) and arm the frame loop.
// Until step 3 the page's status reads `loading`; any failure publishes `failed` with the reason, because a runner
// polls the status and stops only at passed, failed or none.
#define SDL_MAIN_HANDLED  // the app's own `main` runs
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <emscripten.h>
#include <emscripten/html5.h>

#include <cstdlib>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bridge.hpp"
#include "host.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/launch_options.hpp"
#include "retreat_engine_core/script_status.hpp"
#include "retreat_engine_input/input.hpp"
#include "retreat_engine_platform/platform.hpp"
#include "retreat_engine_platform/render_host.hpp"
#include "retreat_engine_ui/ui.hpp"
#include "sdl_input.hpp"

// NOLINTBEGIN: JavaScript bodies, not C++ (clang-format would split `!==` and `...` here)
// clang-format off
EM_JS(int, js_gpu_api_present, (), { return typeof navigator !== "undefined" && navigator.gpu ? 1 : 0; });
EM_JS(int, js_query_count, (), { return new URLSearchParams(window.location.search).size; });
EM_JS(char*, js_query_key, (int index),
      { return stringToNewUTF8([...new URLSearchParams(window.location.search).keys()][index]); });
EM_JS(char*, js_query_value, (int index),
      { return stringToNewUTF8([...new URLSearchParams(window.location.search).values()][index]); });
EM_JS(char*, js_fragment, (), {
    const fragment = window.location.hash.replace(/^#/, "");
    // The play token must not stay in the address bar or the history (as in the Rust page).
    if (fragment.includes("play_token=")) history.replaceState(null, "", window.location.pathname + window.location.search);
    return stringToNewUTF8(fragment);
});
// Whether the browser holds the pointer for the game's canvas now; the focus, so keys reach SDL.
EM_JS(int, js_pointer_locked, (), {
    return typeof document !== "undefined" && document.pointerLockElement === document.getElementById("retreat-canvas") ? 1 : 0;
});
EM_JS(void, js_focus_canvas, (), {
    const canvas = document.getElementById("retreat-canvas");
    canvas.addEventListener("pointerdown", () => canvas.focus());
    // SDL reports a window blur, not the canvas's: without this, a key released outside the canvas stays down.
    canvas.addEventListener("blur", () => { Module.retreatCanvasBlurred = true; });
    canvas.focus();
    // One pointer lock request at a time. SDL asks on a click while the cursor rule asks again, and Chrome rejects a
    // second request while one is in flight and then never grants the lock to a later click.
    const request = canvas.requestPointerLock;
    let pending = false;
    const settled = () => { pending = false; };
    canvas.requestPointerLock = (...args) => {
        if (pending || document.pointerLockElement === canvas) return;
        pending = true;
        const result = request.apply(canvas, args);
        if (result) {
            result.then(settled, settled);
        } else {
            document.addEventListener("pointerlockchange", settled, { once: true });
            document.addEventListener("pointerlockerror", settled, { once: true });
        }
    };
});
EM_JS(int, js_take_canvas_blur, (), {
    const blurred = Module.retreatCanvasBlurred ? 1 : 0;
    Module.retreatCanvasBlurred = false;
    return blurred;
});
// The bridge exists only on the game's page (web/index_cpp.html). Under node (the unit tests run there) there is
// none: nothing is queued and replies, status and pictures go nowhere.
EM_JS(int, js_bridge_pop, (), {
    if (typeof window === "undefined" || !window.__retreatBridge) return 0;
    const request = window.__retreatBridge.queue.shift();
    window.__retreatBridge.current = request;
    return request ? request.id : 0;
});
EM_JS(char*, js_bridge_current_line, (), { return stringToNewUTF8(window.__retreatBridge.current.line); });
EM_JS(void, js_bridge_reply, (int id, int ok, const char* text), {
    if (typeof window !== "undefined" && window.__retreatBridge)
        window.__retreatBridge.reply(id, ok !== 0, UTF8ToString(text));
});
EM_JS(void, js_bridge_status, (const char* json), {
    if (typeof window !== "undefined" && window.__retreatBridge) window.__retreatBridge.setStatus(UTF8ToString(json));
});
EM_JS(void, js_bridge_store, (const char* name, const unsigned char* bytes, int length), {
    // Copied now: a memory growth replaces the heap views.
    if (typeof window !== "undefined" && window.__retreatBridge) {
        window.__retreatBridge.store(UTF8ToString(name), HEAPU8.slice(bytes, bytes + length));
    }
});
// Assets are fetched with `window.fetch` (so a page cache can wrap it) and polled once a frame.
EM_JS(void, js_fetch_asset, (int id, const char* url), {
    const loads = (Module.retreatAssets = Module.retreatAssets || new Map());
    let address = UTF8ToString(url);
    // Absolute against the page's own address, so a page served under a folder asks (and the art cache keys) the file
    // it means.
    if (typeof document !== "undefined") address = new URL(address, document.baseURI).href;
    loads.set(id, null);
    let status = 0;
    fetch(address)
        .then((response) => {
            status = response.status;
            if (!response.ok) throw new Error("HTTP " + response.status);
            return response.arrayBuffer();
        })
        .then((buffer) => loads.set(id, { bytes: new Uint8Array(buffer) }))
        .catch((error) => loads.set(id, { error: "cannot fetch " + address + ": " + error.message, status }));
});
// -2 pending, -1 failed, -3 not found (HTTP 404), otherwise the number of bytes.
EM_JS(int, js_asset_size, (int id), {
    const load = Module.retreatAssets.get(id);
    if (!load) return -2;
    return load.bytes ? load.bytes.length : load.status === 404 ? -3 : -1;
});
EM_JS(char*, js_asset_error, (int id), { return stringToNewUTF8(Module.retreatAssets.get(id).error); });
EM_JS(void, js_asset_copy, (int id, unsigned char* target),
      { HEAPU8.set(Module.retreatAssets.get(id).bytes, target); });
EM_JS(void, js_asset_forget, (int id), { Module.retreatAssets.delete(id); });
// The page's <input> over each text field (window.__retreatText, index_cpp.html).
EM_JS(void, js_text_begin, (), {
    if (typeof window !== "undefined" && window.__retreatText) window.__retreatText.begin();
});
EM_JS(void, js_text_field,
      (const char* key, float left, float top, float width, float height, const char* text, int max_chars,
       int focused),
      {
          if (typeof window !== "undefined" && window.__retreatText) {
              window.__retreatText.field(UTF8ToString(key), left, top, width, height, UTF8ToString(text), max_chars,
                                         focused !== 0);
          }
      });
EM_JS(void, js_text_end, (), {
    if (typeof window !== "undefined" && window.__retreatText) window.__retreatText.end();
});
// The oldest thing the player did with an input, as "<kind 0-3><key>\n<text>"; null when there is none.
EM_JS(char*, js_text_next, (), {
    const event = typeof window !== "undefined" && window.__retreatText && window.__retreatText.next();
    return event ? stringToNewUTF8(event) : 0;
});
// clang-format on
// NOLINTEND

namespace retreat::engine_platform {

std::optional<BridgeRequest> bridge_take_request() {
    const int id = js_bridge_pop();
    if (id == 0) {
        return std::nullopt;
    }
    char* line = js_bridge_current_line();
    BridgeRequest request{.id = static_cast<std::uint32_t>(id), .line = line};
    std::free(line);  // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory): from stringToNewUTF8
    return request;
}

void bridge_reply(std::uint32_t id, bool ok, std::string_view text) {
    js_bridge_reply(static_cast<int>(id), ok ? 1 : 0, std::string(text).c_str());
}

void bridge_publish_status(std::string_view json) {
    js_bridge_status(std::string(json).c_str());
}

std::expected<void, std::string> store_snapshot(std::string_view name, std::span<const std::uint8_t> png) {
    js_bridge_store(std::string(name).c_str(), png.data(), static_cast<int>(png.size()));
    return {};
}

namespace {

std::string take_string(char* text);

class FetchAssetSource final : public engine_core::AssetSource {
public:
    std::shared_ptr<engine_core::AssetLoad> load(const engine_core::AssetLocation& location) override {
        auto load = std::make_shared<engine_core::AssetLoad>();
        const int id = next_id_++;
        js_fetch_asset(id, engine_core::asset_file_path(engine_core::assets_folder_name, engine_core::licensed_folder,
                                                        location.path)
                               .c_str());
        pending_.emplace(id, load);
        return load;
    }

    // Hands arrived files to their loads. Called between frames, never inside one.
    void poll() {
        std::erase_if(pending_, [](auto& entry) {
            const int size = js_asset_size(entry.first);
            if (size == -2) {
                return false;
            }
            if (size < 0) {
                entry.second->result = std::unexpected(
                    engine_core::AssetError{.code = size == -3 ? engine_core::AssetErrorCode::NotFound
                                                               : engine_core::AssetErrorCode::ReadFailed,
                                            .message = take_string(js_asset_error(entry.first))});
            } else {
                std::vector<std::byte> bytes(static_cast<std::size_t>(size));
                js_asset_copy(entry.first, reinterpret_cast<unsigned char*>(bytes.data()));  // NOLINT
                entry.second->result = std::move(bytes);
            }
            js_asset_forget(entry.first);
            return true;
        });
    }

private:
    int next_id_ = 1;
    std::map<int, std::shared_ptr<engine_core::AssetLoad>> pending_;
};

// The one startup in progress and then the one running host (a page has exactly one app). Heap-held for the life of
// the page: nothing is destroyed on the web.
struct WebApp {
    engine_core::LaunchOptions options;
    AddGamePlugins add_game_plugins = nullptr;
    std::optional<ScriptSource> script;
    bool script_ready = true;
    bool offer_ready = true;
    std::unique_ptr<engine_gpu::GpuDevice> device;
    bool device_ready = false;
    bool failed = false;
    std::unique_ptr<Host> host;
    // SDL takes the canvas's input; it makes no GL or WebGPU context, so the device can claim the canvas.
    SDL_Window* window = nullptr;
    // Owned by the host's Assets resource.
    FetchAssetSource* assets = nullptr;
    double previous_ms = -1.0;
};

WebApp& web_app() {
    static WebApp instance;
    return instance;
}

// The window in CSS pixels, which is what the canvas is drawn at (no high pixel density on the web) and what the UI
// lays out in. The page's CSS fills the browser window with the canvas; SDL follows it.
std::pair<std::uint32_t, std::uint32_t> window_size() {
    int width = 0;
    int height = 0;
    if (web_app().window == nullptr || !SDL_GetWindowSize(web_app().window, &width, &height) || width <= 0 ||
        height <= 0) {
        return {default_render_width, default_render_height};
    }
    return {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
}

std::string take_string(char* text) {
    std::string out = text;
    std::free(text);  // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory): from stringToNewUTF8
    return out;
}

void fail_startup(const std::string& message) {
    web_app().failed = true;
    bridge_publish_status(engine_core::script_status_json(engine_core::ScriptProgress{
        .kind = engine_core::ScriptProgress::Kind::Failed, .last_line = 0, .failure = message}));
}

void read_page_fields(engine_api::World& world) {
    for (char* raw = js_text_next(); raw != nullptr; raw = js_text_next()) {
        const std::string event = take_string(raw);
        const std::size_t line = event.find('\n');
        if (event.empty() || line == std::string::npos || event[0] < '0' || event[0] > '3') {
            continue;
        }
        const std::string_view all = event;
        engine_ui::apply_page_field_event(world, static_cast<engine_ui::PageFieldEvent>(event[0] - '0'),
                                          all.substr(1, line - 1), all.substr(line + 1));
    }
}

// JavaScript cannot run between the events read above and this, so the page never gets text older than its own.
void show_page_fields(engine_api::World& world) {
    js_text_begin();
    for (const engine_ui::PageTextField& field : engine_ui::page_text_fields(world)) {
        js_text_field(field.key.c_str(), field.rect.left, field.rect.top, field.rect.width, field.rect.height,
                      field.text.c_str(), static_cast<int>(field.max_chars), field.focused ? 1 : 0);
    }
    js_text_end();
}

void frame(void* /*unused*/) {
    WebApp& app = web_app();
    const double now = emscripten_get_now();
    const double delta_ms = app.previous_ms < 0.0 ? 0.0 : now - app.previous_ms;
    app.previous_ms = now;
    try {
        app.assets->poll();
        engine_api::World& world = app.host->world();
        world.resource<engine_input::PointerFacts>() =
            engine_input::PointerFacts{.has_window = true, .locked = js_pointer_locked() != 0};
        static_cast<void>(poll_sdl_input(world));  // a page is closed by the browser, not by an event
        read_page_fields(world);
        if (js_take_canvas_blur() != 0) {
            world.resource<engine_input::PendingInputEvents>().events.emplace_back(engine_input::FocusLostEvent{});
        }
        app.host->frame(static_cast<engine_api::DurationNs>(delta_ms * 1'000'000.0));
        apply_cursor_request(world, app.window);
        show_page_fields(world);
    } catch (const std::exception& error) {
        // A fatal error ends the page's app, but the page keeps answering `status()` with the reason.
        emscripten_cancel_main_loop();
        fail_startup(std::string("the app stopped on an internal error: ") + error.what());
    }
}

// Step 3: runs when the script, the server offer and the device are all there.
void start_if_ready() {
    WebApp& app = web_app();
    if (app.failed || !app.script_ready || !app.offer_ready || !app.device_ready) {
        return;
    }
    const bool has_device = app.device != nullptr;
    auto assets = std::make_unique<FetchAssetSource>();
    app.assets = assets.get();
    auto host = Host::create(app.options, std::move(app.script), std::move(app.device), has_device,
                             app.add_game_plugins, std::move(assets));
    if (!host) {
        fail_startup(host.error());
        return;
    }
    app.host = std::move(*host);
    engine_ui::use_page_text_fields(app.host->app().world());
    // The canvas's size now; later changes arrive as SDL window events (poll_sdl_input).
    const auto [width, height] = window_size();
    resize_render(app.host->app().world(), width, height);
    lay_out_to_window(app.host->app().world(), app.window);
    emscripten_set_main_loop_arg(&frame, nullptr, 0, false);
}

void device_created(std::unique_ptr<engine_gpu::GpuDevice> device, const std::string& why) {
    WebApp& app = web_app();
    if (device == nullptr) {
        fail_startup("no GPU device: " + why);
        return;
    }
    app.device = std::move(device);
    app.device_ready = true;
    start_if_ready();
}

void create_device() {
    using engine_core::GpuChoice;
    engine_gpu::DeviceRequest request;
    request.surface.canvas_selector = "#retreat-canvas";
    const auto [width, height] = window_size();
    request.surface.width = width;
    request.surface.height = height;
    const GpuChoice choice = web_app().options.gpu;
    const auto webgl2 = [request](const std::string& why_not_webgpu) {
        engine_gpu::create_webgl2_device(
            request, [why_not_webgpu](std::unique_ptr<engine_gpu::GpuDevice> device, std::string why) {
                device_created(std::move(device), why_not_webgpu.empty() ? why : why_not_webgpu + "; " + why);
            });
    };
    if (choice == GpuChoice::WebGl2) {
        webgl2("");
        return;
    }
    // WebGPU functions are called only when the browser has the API (a missing `navigator.gpu`, as in an insecure page,
    // may abort inside the library instead of answering "unavailable").
    if (js_gpu_api_present() == 0) {
        if (choice == GpuChoice::WebGpu) {
            fail_startup("?gpu=webgpu was asked for but this browser page has no WebGPU (navigator.gpu is missing)");
        } else {
            webgl2("WebGPU is not available in this page");
        }
        return;
    }
    engine_gpu::create_webgpu_device(request,
                                     [choice, webgl2](std::unique_ptr<engine_gpu::GpuDevice> device, std::string why) {
                                         if (device != nullptr) {
                                             device_created(std::move(device), "");
                                         } else if (choice == GpuChoice::WebGpu) {
                                             device_created(nullptr, why);
                                         } else {
                                             webgl2(why);
                                         }
                                     });
}

// Before the device: SDL takes the canvas's input and size (no context of its own).
std::optional<std::string> create_input_window(std::string_view title) {
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_CANVAS_SELECTOR, "#retreat-canvas");
    // The canvas's keys only, not the whole page's.
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#retreat-canvas");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return std::string("SDL_Init failed: ") + SDL_GetError();
    }
    web_app().window = SDL_CreateWindow(std::string(title).c_str(), static_cast<int>(default_render_width),
                                        static_cast<int>(default_render_height), SDL_WINDOW_RESIZABLE);
    if (web_app().window == nullptr) {
        return std::string("SDL_CreateWindow failed: ") + SDL_GetError();
    }
    js_focus_canvas();
    return std::nullopt;
}

// The page's `retreat-server.json`: which game server to join. No file is no server.
void offer_fetched(unsigned /*handle*/, void* /*argument*/, void* data, unsigned size) {
    WebApp& app = web_app();
    const auto offer = engine_core::parse_server_offer(
        std::string_view(static_cast<const char*>(data), static_cast<std::size_t>(size)));
    if (!offer) {
        fail_startup("launch: " + offer.error());
        return;
    }
    if (*offer) {
        app.options.join_offered_server(**offer);
    }
    app.offer_ready = true;
    start_if_ready();
}

void offer_failed(unsigned /*handle*/, void* /*argument*/, int status, const char* why) {
    if (status != 404) {
        fail_startup("launch: cannot fetch retreat-server.json (HTTP " + std::to_string(status) + " " + why +
                     "); reload the page");
        return;
    }
    web_app().offer_ready = true;
    start_if_ready();
}

void script_fetched(void* /*argument*/, void* data, int size) {
    WebApp& app = web_app();
    app.script = ScriptSource{.name = *app.options.commands_file,
                              .text = std::string(static_cast<const char*>(data), static_cast<std::size_t>(size))};
    app.script_ready = true;
    start_if_ready();
}

void script_fetch_failed(void* /*argument*/) {
    fail_startup(
        "cannot fetch the command script `" + *web_app().options.commands_file +
        "`; it must be a path the page's server serves (scripts/verify/<name>.cmds is copied by build_web.mjs)");
}

}  // namespace

int launch(int /*argc*/, char** /*argv*/, std::string_view window_title, AddGamePlugins add_game_plugins) {
    WebApp& app = web_app();
    app.add_game_plugins = add_game_plugins;
    std::vector<std::pair<std::string, std::string>> pairs;
    for (int index = 0; index < js_query_count(); ++index) {
        pairs.emplace_back(take_string(js_query_key(index)), take_string(js_query_value(index)));
    }
    auto options = engine_core::LaunchOptions::from_url_query_pairs(pairs);
    if (!options) {
        fail_startup("launch: " + options.error().message);
        return 0;
    }
    app.options = *options;
    if (const auto token = engine_core::play_token_of_fragment(take_string(js_fragment()))) {
        app.options.identity_token = *token;
    }
    if (app.options.commands_file) {
        app.script_ready = false;
        emscripten_async_wget_data(app.options.commands_file->c_str(), nullptr, &script_fetched, &script_fetch_failed);
    }
    if (app.options.net.mode == engine_core::NetLaunch::Mode::Off) {
        app.offer_ready = false;
        emscripten_async_wget2_data("retreat-server.json", "GET", "", nullptr, 1, &offer_fetched, &offer_failed,
                                    nullptr);
    }
    if (const auto failure = create_input_window(window_title)) {
        fail_startup("launch: " + *failure);
        return 0;
    }
    create_device();
    return 0;
}

}  // namespace retreat::engine_platform
