// The neutral input events: what the platform (SDL, on both targets) and the script commands that act like a mouse
// or keyboard (`input.pointer_*`, `input.type_keys`, `input.press_key`) produce. They name no input library.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "retreat_engine_api/input_key.hpp"

namespace retreat::engine_input {

// Keys that edit text but cannot be bound to an action (the UI reads them).
enum class EditKey : std::uint8_t { Backspace, Delete, Home, End };

// A key or mouse button going down or up. Exactly one of `key` and `edit` is set.
struct KeyEvent {
    std::optional<engine_api::InputKey> key;
    std::optional<EditKey> edit;
    bool down = false;
    // An operating system key repeat: never changes which keys are down.
    bool repeat = false;
    // The right Shift key, which is no `InputKey`.
    bool right_shift = false;
};

// Typed text (UTF-8), for text fields.
struct TextEvent {
    std::string text;
};

// The pointer moved. `x`/`y` are logical window pixels from the top-left corner; `dx`/`dy` the raw movement (what
// mouse look reads).
struct PointerMoveEvent {
    float x = 0.0F;
    float y = 0.0F;
    float dx = 0.0F;
    float dy = 0.0F;
};

struct WheelEvent {
    float x = 0.0F;
    float y = 0.0F;
};

// The window lost the keyboard focus: every key is released.
struct FocusLostEvent {};

using InputEvent = std::variant<KeyEvent, TextEvent, PointerMoveEvent, WheelEvent, FocusLostEvent>;

[[nodiscard]] inline InputEvent key_event(engine_api::InputKey key, bool down, bool repeat = false) {
    return KeyEvent{.key = key, .edit = std::nullopt, .down = down, .repeat = repeat};
}

[[nodiscard]] inline InputEvent edit_key_event(EditKey key, bool down, bool repeat = false) {
    return KeyEvent{.key = std::nullopt, .edit = key, .down = down, .repeat = repeat};
}

[[nodiscard]] inline InputEvent text_event(std::string text) {
    return TextEvent{.text = std::move(text)};
}

}  // namespace retreat::engine_input
