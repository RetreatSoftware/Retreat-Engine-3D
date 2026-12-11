// Native entry: an SDL3 window, or headless.
//
//   retreat_spike_ui [--headless] [--software] [--commands <file>] [--out <dir>] [--frames <n>]
//                    [--real-input]
//
// `--commands` runs one line per frame; `snapshot <name>` writes <out>/<name>.png. `--real-input`
// (needs a window) clicks, types and drags with Win32 messages posted to its own window, so they go
// through Windows, SDL and the one translation like a mouse and keyboard, and checks the results.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <windows.h>

#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <print>
#include <string>
#include <string_view>

#include "app.hpp"
#include "bench.hpp"
#include "png.hpp"

namespace {

using retreat_spike_render::Pixels;
using retreat_spike_ui::App;
using Clock = std::chrono::steady_clock;

struct Options {
    bool headless = false;
    bool software = false;
    bool real_input = false;
    std::string commands;
    std::string out = ".";
    int frames = 0;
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
        } else if (argument == "--real-input") {
            options.real_input = true;
        } else if (argument == "--commands") {
            options.commands = value();
        } else if (argument == "--out") {
            options.out = value();
        } else if (argument == "--frames") {
            options.frames = std::stoi(value());
        } else {
            std::println(stderr, "unknown argument {}", argv[i]);
        }
    }
    return options;
}

void pump(App& app) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        app.handle_event(event);
    }
}

bool snapshot(retreat_spike_render::GpuDevice& device, App& app, const std::string& path) {
    std::vector<std::uint8_t> png;
    device.read_pixels(app.color(), [&](const Pixels& pixels) { png = retreat_spike_render::encode_png(pixels); });
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));  // NOLINT
    std::println("snapshot={}", path);
    return !png.empty() && static_cast<bool>(file);
}

/// One frame of the window: events, draw, present.
void window_frame(retreat_spike_render::GpuDevice& device, App& app) {
    pump(app);
    app.frame();
    device.present(app.color());
}

/// Win32 messages to our own window, a frame or two apart. The pointer is moved onto each point
/// first: SDL takes a button's position, and the position after a leave, from the real cursor. It is
/// put back afterwards.
class RealInput {
public:
    RealInput(HWND window, retreat_spike_render::GpuDevice& device, App& app)
        : window_(window), device_(device), app_(app) {
        GetCursorPos(&before_);
    }
    RealInput(const RealInput&) = delete;
    RealInput& operator=(const RealInput&) = delete;
    RealInput(RealInput&&) = delete;
    RealInput& operator=(RealInput&&) = delete;
    ~RealInput() {
        SetCursorPos(before_.x, before_.y);
    }

    void move(retreat_spike_ui::Vec2 at, bool held) {
        hover(at);
        post(WM_MOUSEMOVE, held ? MK_LBUTTON : 0, point(at));
    }
    void press(retreat_spike_ui::Vec2 at) {
        hover(at);
        post(WM_LBUTTONDOWN, MK_LBUTTON, point(at));
    }
    void release(retreat_spike_ui::Vec2 at) {
        hover(at);
        post(WM_LBUTTONUP, 0, point(at));
    }
    void click(retreat_spike_ui::Vec2 at) {
        move(at, false);
        press(at);
        release(at);
    }
    void type(std::string_view text) {
        for (const char character : text) {
            post(WM_CHAR, static_cast<WPARAM>(character), 1);
        }
    }
    void key(UINT virtual_key) {
        const UINT scancode = MapVirtualKeyW(virtual_key, MAPVK_VK_TO_VSC);
        const LPARAM down = 1 | (static_cast<LPARAM>(scancode) << 16);
        post(WM_KEYDOWN, virtual_key, down);
        post(WM_KEYUP, virtual_key, down | (static_cast<LPARAM>(3) << 30));
    }

private:
    void hover(retreat_spike_ui::Vec2 at) {
        POINT screen{.x = static_cast<LONG>(at.x), .y = static_cast<LONG>(at.y)};
        ClientToScreen(window_, &screen);
        SetCursorPos(screen.x, screen.y);
        window_frame(device_, app_);
    }
    static LPARAM point(retreat_spike_ui::Vec2 at) {
        return MAKELPARAM(static_cast<int>(at.x), static_cast<int>(at.y));
    }
    void post(UINT message, WPARAM word, LPARAM value) {
        PostMessageW(window_, message, word, value);
        window_frame(device_, app_);
    }

    HWND window_;
    retreat_spike_render::GpuDevice& device_;
    App& app_;
    POINT before_{};
};

retreat_spike_ui::Vec2 center_of(const App& app, const std::string& id) {
    for (const retreat_spike_ui::UiElement& element : app.scene().elements) {
        if (element.id == id) {
            return {.x = element.rect.left + element.rect.width / 2.0F,
                    .y = element.rect.top + element.rect.height / 2.0F};
        }
    }
    std::println(stderr, "no element {}", id);
    return {};
}

/// True when every check passed.
bool real_input_check(HWND window, retreat_spike_render::GpuDevice& device, App& app, const std::string& out) {
    RealInput input(window, device, app);
    bool passed = true;
    if (SDL_GetKeyboardFocus() == nullptr) {
        std::println("FAIL the window is not in front: Windows gives it no typed text");
        passed = false;
    }
    const auto check = [&](const std::string& line) {
        const auto result = app.run_line(line);
        std::println("{} {}{}", result ? "ok  " : "FAIL", line, result ? "" : ": " + result.error());
        passed = passed && result.has_value();
    };
    for (int i = 0; i < 5; ++i) {
        window_frame(device, app);
    }
    input.click(center_of(app, "field-login-name"));
    check("assert.ui_focused login name");
    input.type("Ada");
    window_frame(device, app);
    check("assert.ui_field login name Ada");
    passed = snapshot(device, app, out + "/real_input_typed.png") && passed;
    input.key(VK_RETURN);
    window_frame(device, app);
    check(R"(assert.dispatched "game.say \"Ada\"")");
    input.click(center_of(app, "button-actions-extract"));
    window_frame(device, app);
    check("assert.dispatched \"game.use extract\"");

    const auto start = retreat_spike_ui::item_point(app.model(), "bag", "sword", {.x = 0, .y = 0});
    const retreat_spike_ui::GridWindow* chest = app.scene().grids.window("chest");
    const float cell = app.scene().grids.cell;
    const retreat_spike_ui::Vec2 target{.x = chest->cells.left + 0.5F * cell, .y = chest->cells.top + 4.5F * cell};
    input.move(*start, false);
    input.press(*start);
    input.move(target, true);
    input.key('R');
    input.move(target, true);
    passed = snapshot(device, app, out + "/real_input_drag.png") && passed;
    input.release(target);
    window_frame(device, app);
    window_frame(device, app);
    // Turned, the 1x3 sword covers 3x1 at the bottom left of the chest.
    check("assert.grid_item chest sword 0 4 1");
    return passed;
}

}  // namespace

int main(int argc, char** argv) {
    const Clock::time_point start = Clock::now();
    const Options options = parse(argc, argv);
    retreat_spike_render::DeviceRequest request;
    request.software = options.software;

    SDL_Window* window = nullptr;
    HWND native = nullptr;
    if (!options.headless) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            std::println(stderr, "SDL_Init: {}", SDL_GetError());
            return 1;
        }
        SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW, "1");  // --real-input needs the keyboard focus
        window = SDL_CreateWindow("Retreat UI spike", static_cast<int>(request.surface.width),
                                  static_cast<int>(request.surface.height),
                                  options.real_input ? SDL_WINDOW_ALWAYS_ON_TOP : 0);
        if (window == nullptr) {
            std::println(stderr, "SDL_CreateWindow: {}", SDL_GetError());
            return 1;
        }
        const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
        native = static_cast<HWND>(SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        request.surface.native_window = native;
        request.surface.native_instance =
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
        SDL_StartTextInput(window);
        if (options.real_input) {
            SDL_RaiseWindow(window);
        }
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

    bool passed = true;
    std::string error;
    {
        App app(*device, {.width = request.surface.width,
                          .height = request.surface.height,
                          .asset_root = RETREAT_SPIKE_ASSETS,
                          .theme_path = RETREAT_SPIKE_THEME});
        if (!app.failure().empty()) {
            std::println(stderr, "{}", app.failure());
            return 1;
        }
        app.frame();
        device->read_pixels(app.color(), [](const Pixels&) {});
        std::println("startup_ms={:.1f}", std::chrono::duration<double, std::milli>(Clock::now() - start).count());

        if (!options.commands.empty()) {
            std::ifstream file(options.commands, std::ios::binary);
            const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
            const std::vector<std::string> lines = retreat_spike_ui::script_lines(text);
            passed = !lines.empty();
            for (const std::string& line : lines) {
                app.frame();
                if (line.starts_with("snapshot ")) {
                    passed = snapshot(*device, app, options.out + "/" + line.substr(9) + ".png") && passed;
                    continue;
                }
                if (const auto result = app.run_line(line); !result) {
                    std::println(stderr, "{}: {}", line, result.error());
                    passed = false;
                    break;
                }
            }
        }
        if (options.real_input && window != nullptr) {
            passed = real_input_check(native, *device, app, options.out) && passed;
        }
        if (options.frames > 0) {
            const auto now = [] {
                return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count();
            };
            for (const bool dragging : {false, true}) {
                const double begin = now();
                static_cast<void>(retreat_spike_ui::frame_milliseconds(app, dragging, options.frames, now));
                device->read_pixels(app.color(), [](const Pixels&) {});
                std::println("{}_frame_ms={:.3f} draws={} vertices={} indices={}", dragging ? "drag" : "still",
                             (now() - begin) / options.frames, app.stats().draws, app.stats().vertices,
                             app.stats().indices);
            }
        }
        error = device->error();
    }
    device.reset();
    if (window != nullptr) {
        SDL_DestroyWindow(window);
        SDL_Quit();
    }
    if (!error.empty()) {
        std::println(stderr, "gpu error: {}", error);
        return 1;
    }
    std::println("{}", passed ? "PASSED" : "FAILED");
    return passed ? 0 : 1;
}
