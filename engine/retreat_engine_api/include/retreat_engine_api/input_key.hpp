// The keys and mouse buttons an action can be bound to (port of `InputKey` / `INPUT_KEY_NAMES`,
// retreat_engine_api/src/input_actions.rs). `input_key_names` is the ONE name table: parsing, messages and the
// iteration order of "keys pressed this frame" all read it. It names no input library; the platform maps these
// onto SDL scancodes (retreat_engine_platform, sdl_input.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace retreat::engine_api {

// The order is the Rust order (it decides which key a capture takes when two go down in one frame).
enum class InputKey : std::uint8_t {
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Digit0,
    Digit1,
    Digit2,
    Digit3,
    Digit4,
    Digit5,
    Digit6,
    Digit7,
    Digit8,
    Digit9,
    Space,
    Enter,
    Escape,
    Tab,
    F1,
    ArrowLeft,
    ArrowRight,
    ArrowUp,
    ArrowDown,
    ShiftLeft,
    ControlLeft,
    MouseLeft,
    MouseRight,
    MouseMiddle
};

struct InputKeyName {
    std::string_view name;
    InputKey key;
};

inline constexpr std::size_t input_key_count = 50;

extern const std::array<InputKeyName, input_key_count> input_key_names;

[[nodiscard]] bool is_mouse_button(InputKey key);
// The name used in commands and messages.
[[nodiscard]] std::string_view input_key_name(InputKey key);
// The name a player reads on a button or prompt (`1`, `Left Mouse`).
[[nodiscard]] std::string_view input_key_display_name(InputKey key);
// The key called `name` (ASCII case-insensitive), or an error that lists every valid name.
[[nodiscard]] std::expected<InputKey, std::string> parse_input_key(std::string_view name);

}  // namespace retreat::engine_api
