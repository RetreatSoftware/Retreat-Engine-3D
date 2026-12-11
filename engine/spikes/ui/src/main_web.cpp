// Browser entry: SDL3 owns the canvas's input, the renderer spike's device draws on it. URL:
// ?gpu=webgpu|webgl2 (default: WebGPU, WebGL2 without an adapter). web/shot.mjs drives it through
// `Module.uiRun(line)`, `uiDispatched()`, `uiElement(id)`, `uiStats()`, `uiBench(dragging, frames)`.
#include <SDL3/SDL.h>
#include <emscripten.h>
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <memory>
#include <string>

#include "app.hpp"
#include "bench.hpp"

namespace {

using retreat_spike_render::GpuDevice;
using retreat_spike_render::Pixels;
using retreat_spike_ui::App;

// NOLINTBEGIN: JavaScript bodies, not C++
EM_JS(double, now_ms, (), { return performance.now(); });
EM_JS(void, publish_status, (const char* status), { window.__ui = UTF8ToString(status); });
// NOLINTEND

struct State {
    std::unique_ptr<GpuDevice> device;
    std::unique_ptr<App> app;
};

State& state() {
    static State instance;
    return instance;
}

void tick() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        state().app->handle_event(event);
    }
    state().app->frame();
    state().device->present(state().app->color());
}

std::string ui_run(const std::string& line) {
    const auto result = state().app->run_line(line);
    return result ? std::string{} : result.error();
}

std::string ui_dispatched() {
    std::string all;
    for (const std::string& line : state().app->dispatched()) {
        all += line + "\n";
    }
    return all;
}

/// "x,y" of the element's center, or empty.
std::string ui_element(const std::string& id) {
    for (const retreat_spike_ui::UiElement& element : state().app->scene().elements) {
        if (element.id == id) {
            return std::to_string(element.rect.left + element.rect.width / 2.0F) + "," +
                   std::to_string(element.rect.top + element.rect.height / 2.0F);
        }
    }
    return {};
}

std::string ui_stats() {
    const auto& stats = state().app->stats();
    return "adapter=" + state().device->adapter_name() + " draws=" + std::to_string(stats.draws) +
           " vertices=" + std::to_string(stats.vertices) + " error=" + state().device->error();
}

// Sets `window.__uiBench` once the GPU has finished.
void ui_bench(bool dragging, int frames) {
    const double begin = now_ms();
    static_cast<void>(retreat_spike_ui::frame_milliseconds(*state().app, dragging, frames, now_ms));
    state().device->read_pixels(state().app->color(), [begin, frames](const Pixels&) {
        emscripten::val::global("window").set("__uiBench", (now_ms() - begin) / frames);
    });
}

EMSCRIPTEN_BINDINGS(retreat_spike_ui) {
    emscripten::function("uiRun", &ui_run);
    emscripten::function("uiDispatched", &ui_dispatched);
    emscripten::function("uiElement", &ui_element);
    emscripten::function("uiStats", &ui_stats);
    emscripten::function("uiBench", &ui_bench);
}

std::string url_parameter(const std::string& name) {
    const auto search = emscripten::val::global("window")["location"]["search"];
    const auto parameters = emscripten::val::global("URLSearchParams").new_(search);
    const auto value = parameters.call<emscripten::val>("get", name);
    return value.isNull() ? std::string{} : value.as<std::string>();
}

void start(std::unique_ptr<GpuDevice> device) {
    state().device = std::move(device);
    state().app = std::make_unique<App>(
        *state().device, retreat_spike_ui::AppConfig{.asset_root = "/assets", .theme_path = "/theme/theme.rcss"});
    if (!state().app->failure().empty()) {
        publish_status(state().app->failure().c_str());
        return;
    }
    publish_status(state().device->backend() == retreat_spike_render::BackendKind::WebGpu ? "webgpu" : "webgl2");
    emscripten_set_main_loop(tick, 0, false);
}

}  // namespace

int main() {
    // SDL first (it takes over the canvas's input and size), then the device on the same canvas.
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_CANVAS_SELECTOR, "#canvas");
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#canvas");  // not the whole window's keys
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        publish_status(SDL_GetError());
        return 1;
    }
    SDL_Window* window = SDL_CreateWindow("Retreat UI spike", 1280, 720, 0);
    if (window == nullptr) {
        publish_status(SDL_GetError());
        return 1;
    }
    SDL_StartTextInput(window);

    retreat_spike_render::DeviceRequest request;
    request.surface.canvas_selector = "#canvas";
    const std::string wanted = url_parameter("gpu");
    const auto webgl2 = [request](const std::string& why_not_webgpu) {
        retreat_spike_render::create_webgl2_device(request, [why_not_webgpu](auto device, std::string why) {
            if (!device) {
                publish_status((why_not_webgpu + "; " + why).c_str());
                return;
            }
            start(std::move(device));
        });
    };
    if (wanted == "webgl2") {
        webgl2("WebGL2 asked for");
        return 0;
    }
    retreat_spike_render::create_webgpu_device(request, [webgl2, wanted](auto device, std::string why) {
        if (device) {
            start(std::move(device));
        } else if (wanted == "webgpu") {
            publish_status(why.c_str());
        } else {
            webgl2(why);
        }
    });
    return 0;
}
