// Web size baseline: the same SDL window, device and PNG readback as the UI spike without RmlUi,
// FreeType or the spike's UI code, so the difference is what the UI adds.
#include <SDL3/SDL.h>
#include <emscripten.h>

#include <memory>
#include <string>

#include "png.hpp"
#include "retreat_spike_render/gpu_device.hpp"

namespace {

std::unique_ptr<retreat_spike_render::GpuDevice>& device() {
    static std::unique_ptr<retreat_spike_render::GpuDevice> instance;
    return instance;
}

}  // namespace

int main() {
    if (!SDL_Init(SDL_INIT_VIDEO) || SDL_CreateWindow("baseline", 1280, 720, 0) == nullptr) {
        return 1;
    }
    retreat_spike_render::DeviceRequest request;
    request.surface.canvas_selector = "#canvas";
    const auto ready = [](auto created, std::string) {
        device() = std::move(created);
        if (device()) {
            const auto color = device()->create_texture({.width = 1280,
                                                         .height = 720,
                                                         .format = retreat_spike_render::TextureFormat::Rgba8Unorm,
                                                         .usage = retreat_spike_render::TextureUsage::RenderTarget},
                                                        {});
            device()->render({.color = color}, {});
            device()->read_pixels(color, [](const retreat_spike_render::Pixels& pixels) {
                static_cast<void>(retreat_spike_render::encode_png(pixels));
            });
        }
    };
    retreat_spike_render::create_webgpu_device(request, ready);
    retreat_spike_render::create_webgl2_device(request, ready);
    return 0;
}
