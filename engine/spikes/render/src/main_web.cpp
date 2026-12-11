// Browser entry. URL: ?gpu=webgpu|webgl2 (default: WebGPU, WebGL2 when there is no adapter)
// &instances=<n> &frames=<n> &time=<s>. Publishes `window.__spike` for web/shot.mjs.
#include <emscripten.h>
#include <emscripten/val.h>

#include <memory>
#include <string>

#include "png.hpp"
#include "retreat_spike_render/gpu_device.hpp"
#include "scene.hpp"

namespace {

using retreat_spike_render::GpuDevice;
using retreat_spike_render::Pixels;
using retreat_spike_render::Scene;

// The Emscripten embedded Fox.glb (CMakeLists.txt, --embed-file).
constexpr const char* fox_path = "/Fox.glb";

// NOLINTBEGIN: JavaScript bodies, not C++
EM_JS(double, now_ms, (), { return performance.now(); });
EM_JS(void, publish_failure, (const char* why), { window.__spike = {done : true, error : UTF8ToString(why)}; });
EM_JS(void, publish_result,
      (const char* backend, const char* adapter, double startup, double frame, const char* error,
       const unsigned char* png, int length),
      {
          let text = "";
          for (let i = 0; i < length; i++) text += String.fromCharCode(HEAPU8[png + i]);
          window.__spike = {
              done : true,
              backend : UTF8ToString(backend),
              adapter : UTF8ToString(adapter),
              startup_ms : startup,
              frame_ms : frame,
              error : UTF8ToString(error),
              png : "data:image/png;base64," + btoa(text)
          };
      });
// NOLINTEND

struct App {
    std::unique_ptr<GpuDevice> device;
    std::unique_ptr<Scene> scene;
    std::uint32_t frames = 120;
    float time = 1.0F;
    double startup = 0.0;
    double timing_start = 0.0;
    std::uint32_t shown = 0;
};

App& app() {
    static App instance;
    return instance;
}

std::string url_parameter(const std::string& name) {
    const auto search = emscripten::val::global("window")["location"]["search"];
    const auto parameters = emscripten::val::global("URLSearchParams").new_(search);
    const auto value = parameters.call<emscripten::val>("get", name);
    return value.isNull() ? std::string{} : value.as<std::string>();
}

std::vector<std::byte> read_embedded(const char* path) {
    std::vector<std::byte> bytes;
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) {
        return bytes;
    }
    std::byte chunk[4096];
    for (std::size_t got = std::fread(chunk, 1, sizeof chunk, file); got > 0;
         got = std::fread(chunk, 1, sizeof chunk, file)) {
        bytes.insert(bytes.end(), chunk, chunk + got);
    }
    std::fclose(file);
    return bytes;
}

void report(double frame_ms) {
    app().scene->render(app().time);
    app().device->read_pixels(app().scene->color(), [frame_ms](const Pixels& pixels) {
        const std::vector<std::uint8_t> png = retreat_spike_render::encode_png(pixels);
        const char* backend =
            app().device->backend() == retreat_spike_render::BackendKind::WebGpu ? "webgpu" : "webgl2";
        publish_result(backend, app().device->adapter_name().c_str(), app().startup, frame_ms,
                       app().device->error().c_str(), png.data(), static_cast<int>(png.size()));
    });
}

// A few presented frames (the canvas must work), then `frames` offscreen frames back to back,
// finished when the readback arrives.
void tick() {
    constexpr std::uint32_t presented = 3;
    app().scene->render(app().time);
    app().device->present(app().scene->color());
    if (++app().shown < presented) {
        return;
    }
    emscripten_cancel_main_loop();
    app().timing_start = now_ms();
    for (std::uint32_t i = 0; i < app().frames; ++i) {
        app().scene->render(app().time);
    }
    app().device->read_pixels(app().scene->color(),
                              [](const Pixels&) { report((now_ms() - app().timing_start) / app().frames); });
}

void start(std::unique_ptr<GpuDevice> device) {
    retreat_spike_render::SceneConfig config;
    if (const std::string instances = url_parameter("instances"); !instances.empty()) {
        config.instances = static_cast<std::uint32_t>(std::stoul(instances));
    }
    if (const std::string frames = url_parameter("frames"); !frames.empty()) {
        app().frames = static_cast<std::uint32_t>(std::stoul(frames));
    }
    if (const std::string time = url_parameter("time"); !time.empty()) {
        app().time = std::stof(time);
    }
    app().device = std::move(device);
    app().scene = std::make_unique<Scene>(*app().device, read_embedded(fox_path), config);
    app().scene->render(app().time);
    app().device->read_pixels(app().scene->color(), [](const Pixels&) {
        app().startup = now_ms();
        emscripten_set_main_loop(tick, 0, false);
    });
}

}  // namespace

int main() {
    retreat_spike_render::DeviceRequest request;
    request.surface.canvas_selector = "#canvas";
    const std::string wanted = url_parameter("gpu");

    const auto webgl2 = [request](const std::string& why_not_webgpu) {
        retreat_spike_render::create_webgl2_device(request, [why_not_webgpu](auto device, std::string why) {
            if (!device) {
                publish_failure((why_not_webgpu + "; " + why).c_str());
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
            publish_failure(why.c_str());
        } else {
            webgl2(why);
        }
    });
    return 0;
}
