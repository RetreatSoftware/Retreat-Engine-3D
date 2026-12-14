#include "sdl_input.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_input/input.hpp"
#include "retreat_engine_platform/render_host.hpp"
#include "retreat_engine_ui/ui.hpp"

namespace retreat::engine_platform {

using engine_api::InputKey;
using engine_input::EditKey;

namespace {

InputKey offset_key(InputKey first, int by) {
    return static_cast<InputKey>(static_cast<int>(first) + by);
}

std::optional<InputKey> key_of(SDL_Scancode code) {
    // SDL numbers letters A..Z and digits 1..9 (then 0) consecutively, as InputKey does.
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z) {
        return offset_key(InputKey::A, code - SDL_SCANCODE_A);
    }
    if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9) {
        return offset_key(InputKey::Digit1, code - SDL_SCANCODE_1);
    }
    switch (code) {
        case SDL_SCANCODE_0:
            return InputKey::Digit0;
        case SDL_SCANCODE_SPACE:
            return InputKey::Space;
        case SDL_SCANCODE_RETURN:
            return InputKey::Enter;
        case SDL_SCANCODE_ESCAPE:
            return InputKey::Escape;
        case SDL_SCANCODE_TAB:
            return InputKey::Tab;
        case SDL_SCANCODE_F1:
            return InputKey::F1;
        case SDL_SCANCODE_UP:
            return InputKey::ArrowUp;
        case SDL_SCANCODE_DOWN:
            return InputKey::ArrowDown;
        case SDL_SCANCODE_LEFT:
            return InputKey::ArrowLeft;
        case SDL_SCANCODE_RIGHT:
            return InputKey::ArrowRight;
        case SDL_SCANCODE_LSHIFT:
            return InputKey::ShiftLeft;
        case SDL_SCANCODE_LCTRL:
            return InputKey::ControlLeft;
        default:
            return std::nullopt;
    }
}

std::optional<EditKey> edit_key_of(SDL_Scancode code) {
    switch (code) {
        case SDL_SCANCODE_BACKSPACE:
            return EditKey::Backspace;
        case SDL_SCANCODE_DELETE:
            return EditKey::Delete;
        case SDL_SCANCODE_HOME:
            return EditKey::Home;
        case SDL_SCANCODE_END:
            return EditKey::End;
        default:
            return std::nullopt;
    }
}

std::optional<InputKey> button_of(Uint8 button) {
    switch (button) {
        case SDL_BUTTON_LEFT:
            return InputKey::MouseLeft;
        case SDL_BUTTON_RIGHT:
            return InputKey::MouseRight;
        case SDL_BUTTON_MIDDLE:
            return InputKey::MouseMiddle;
        default:
            return std::nullopt;
    }
}

std::string clipboard_text() {
    const std::unique_ptr<char, decltype(&SDL_free)> text(SDL_GetClipboardText(), &SDL_free);
    return text ? std::string(text.get()) : std::string();
}

}  // namespace

// SDL_Event is a C union; the member read is the one its `type` names.
// NOLINTBEGIN(cppcoreguidelines-pro-type-union-access)
void append_input_events(const SDL_Event& event, std::vector<engine_input::InputEvent>& out) {
    switch (event.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            const bool down = event.type == SDL_EVENT_KEY_DOWN;
            if (const auto key = key_of(event.key.scancode)) {
                out.push_back(engine_input::key_event(*key, down, event.key.repeat));
            } else if (const auto edit = edit_key_of(event.key.scancode)) {
                out.push_back(engine_input::edit_key_event(*edit, down, event.key.repeat));
            } else if (event.key.scancode == SDL_SCANCODE_RSHIFT) {
                engine_input::KeyEvent shift{
                    .key = std::nullopt, .edit = std::nullopt, .down = down, .repeat = false, .right_shift = true};
                out.emplace_back(shift);
            }
            // SDL sends no text for Ctrl+V (the layout's V): paste is ours (a page input pastes by itself).
            if (down && event.key.key == SDLK_V && (event.key.mod & SDL_KMOD_CTRL) != 0) {
                out.push_back(engine_input::text_event(clipboard_text()));
            }
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (const auto button = button_of(event.button.button)) {
                // Where the button went down first, so a click without a movement before it lands there.
                out.emplace_back(engine_input::PointerMoveEvent{.x = event.button.x, .y = event.button.y});
                out.push_back(engine_input::key_event(*button, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN));
            }
            break;
        case SDL_EVENT_MOUSE_MOTION:
            out.emplace_back(engine_input::PointerMoveEvent{
                .x = event.motion.x, .y = event.motion.y, .dx = event.motion.xrel, .dy = event.motion.yrel});
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            out.emplace_back(engine_input::WheelEvent{.x = event.wheel.x, .y = event.wheel.y});
            break;
        case SDL_EVENT_TEXT_INPUT:
            out.push_back(engine_input::text_event(event.text.text));
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            out.emplace_back(engine_input::FocusLostEvent{});
            break;
        default:
            break;
    }
}
// NOLINTEND(cppcoreguidelines-pro-type-union-access)

void lay_out_to_window(engine_api::World& world, SDL_Window* window) {
    int width = 0;
    int height = 0;
    if (window != nullptr && SDL_GetWindowSize(window, &width, &height) && width > 0 && height > 0) {
        engine_ui::set_ui_viewport(world, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
    }
}

bool poll_sdl_input(engine_api::World& world) {
    auto& pending = world.resource<engine_input::PendingInputEvents>().events;
    bool window_closed = false;
    for (SDL_Event event{}; SDL_PollEvent(&event);) {
        window_closed = window_closed || event.type == SDL_EVENT_QUIT;
        append_input_events(event, pending);
        if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            // SDL_Event is a C union; `window` is the member a window event names.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
            resize_render(world, static_cast<std::uint32_t>(event.window.data1),
                          static_cast<std::uint32_t>(event.window.data2));
        }
        if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || event.type == SDL_EVENT_WINDOW_RESIZED ||
            event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
            lay_out_to_window(world, SDL_GetWindowFromID(event.window.windowID));
        }
    }
    return window_closed;
}

void apply_text_input(engine_api::World& world, SDL_Window* window) {
    const auto* fields = world.try_resource<engine_api::UiTextFields>();
    const bool typing = fields != nullptr && fields->is_typing();
    if (typing != SDL_TextInputActive(window)) {
        if (typing) {
            SDL_StartTextInput(window);
        } else {
            SDL_StopTextInput(window);
        }
    }
}

void apply_cursor_request(engine_api::World& world, SDL_Window* window) {
    auto& request = world.resource<engine_input::CursorRequest>();
    const bool locked = SDL_GetWindowRelativeMouseMode(window);
    // Off then on asks a browser for the lock again (it grants one only after a click).
    if (request.ask_again && locked) {
        SDL_SetWindowRelativeMouseMode(window, false);
    }
    if (request.lock != locked || request.ask_again) {
        SDL_SetWindowRelativeMouseMode(window, request.lock);
    }
    request.ask_again = false;
}

}  // namespace retreat::engine_platform
