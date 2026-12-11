// Native entry: an SDL3 window, or headless frames to a PNG.
//
//   retreat_spike_render [--headless] [--software] [--png <file>] [--instances <n>] [--frames <n>] [--time <s>]
//
// Prints `adapter=`, `startup_ms=` (process entry to the first finished frame) and `frame_ms=`.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <print>
#include <string>
#include <string_view>

#include "png.hpp"
#include "retreat_spike_render/gpu_device.hpp"
#include "scene.hpp"

namespace {

using retreat_spike_render::Pixels;
using Clock = std::chrono::steady_clock;

double milliseconds_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Options {
    bool headless = false;
    bool software = false;
    std::string png;
    std::uint32_t instances = 0;
    std::uint32_t frames = 0;  // window: 0 runs until closed
    float time = 1.0F;
};

Options parse(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        const auto value = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (argument == "--headless") {
            options.headless = true;
        } else if (argument == "--software") {
            options.software = true;
        } else if (argument == "--png") {
            options.png = value();
        } else if (argument == "--instances") {
            options.instances = static_cast<std::uint32_t>(std::stoul(value()));
        } else if (argument == "--frames") {
            options.frames = static_cast<std::uint32_t>(std::stoul(value()));
        } else if (argument == "--time") {
            options.time = std::stof(value());
        } else {
            std::println(stderr, "unknown argument {}", argv[i]);
        }
    }
    return options;
}

std::vector<std::byte> read_file(const char* path) {
    std::ifstream file(path, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const auto bytes = std::as_bytes(std::span<const char>(text));
    return {bytes.begin(), bytes.end()};
}

}  // namespace

int main(int argc, char** argv) {
    const Clock::time_point start = Clock::now();
    const Options options = parse(argc, argv);
    retreat_spike_render::SceneConfig config;
    config.instances = options.instances;

    retreat_spike_render::DeviceRequest request;
    request.software = options.software;
    request.surface.width = config.width;
    request.surface.height = config.height;

    SDL_Window* window = nullptr;
    if (!options.headless) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            std::println(stderr, "SDL_Init: {}", SDL_GetError());
            return 1;
        }
        window = SDL_CreateWindow("Retreat renderer spike", static_cast<int>(config.width),
                                  static_cast<int>(config.height), SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (window == nullptr) {
            std::println(stderr, "SDL_CreateWindow: {}", SDL_GetError());
            return 1;
        }
        const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
        request.surface.native_window = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
        request.surface.native_instance =
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
    }

    std::unique_ptr<retreat_spike_render::GpuDevice> device;
    std::string failure;
    retreat_spike_render::create_webgpu_device(request, [&](auto created, std::string why) {
        device = std::move(created);
        failure = std::move(why);
    });
    if (!device) {
        std::println(stderr, "{}", failure);
        return 1;
    }
    std::println("adapter={}", device->adapter_name());

    const std::vector<std::byte> fox = read_file(RETREAT_SPIKE_FOX_GLB);
    retreat_spike_render::Scene scene(*device, fox, config);

    // A first frame, waited for by reading it back.
    scene.render(options.time);
    device->read_pixels(scene.color(), [](const Pixels&) {});
    std::println("startup_ms={:.1f}", milliseconds_since(start));

    if (window != nullptr) {
        bool running = true;
        std::uint32_t shown = 0;
        while (running && (options.frames == 0 || shown < options.frames)) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                running = running && event.type != SDL_EVENT_QUIT;
            }
            scene.render(static_cast<float>(milliseconds_since(start) / 1000.0));
            device->present(scene.color());
            ++shown;
            if (!device->error().empty()) {
                break;
            }
        }
        std::println("window_frames={}", shown);
    } else if (options.frames > 0) {
        const Clock::time_point first = Clock::now();
        for (std::uint32_t i = 0; i < options.frames; ++i) {
            scene.render(options.time);
        }
        device->read_pixels(scene.color(), [](const Pixels&) {});
        std::println("frame_ms={:.3f}", milliseconds_since(first) / options.frames);
    }

    if (!options.png.empty()) {
        scene.render(options.time);
        std::vector<std::uint8_t> png;
        device->read_pixels(scene.color(),
                            [&](const Pixels& pixels) { png = retreat_spike_render::encode_png(pixels); });
        std::ofstream file(options.png, std::ios::binary);
        file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));  // NOLINT
        if (png.empty() || !file) {
            std::println(stderr, "could not write {}", options.png);
            return 1;
        }
    }

    const std::string error = device->error();
    device.reset();
    if (window != nullptr) {
        SDL_DestroyWindow(window);
        SDL_Quit();
    }
    if (!error.empty()) {
        std::println(stderr, "gpu error: {}", error);
        return 1;
    }
    return 0;
}
