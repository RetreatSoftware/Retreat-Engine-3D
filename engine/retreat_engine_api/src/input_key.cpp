#include "retreat_engine_api/input_key.hpp"

namespace retreat::engine_api {

const std::array<InputKeyName, input_key_count> input_key_names = {{
    {.name = "A", .key = InputKey::A},
    {.name = "B", .key = InputKey::B},
    {.name = "C", .key = InputKey::C},
    {.name = "D", .key = InputKey::D},
    {.name = "E", .key = InputKey::E},
    {.name = "F", .key = InputKey::F},
    {.name = "G", .key = InputKey::G},
    {.name = "H", .key = InputKey::H},
    {.name = "I", .key = InputKey::I},
    {.name = "J", .key = InputKey::J},
    {.name = "K", .key = InputKey::K},
    {.name = "L", .key = InputKey::L},
    {.name = "M", .key = InputKey::M},
    {.name = "N", .key = InputKey::N},
    {.name = "O", .key = InputKey::O},
    {.name = "P", .key = InputKey::P},
    {.name = "Q", .key = InputKey::Q},
    {.name = "R", .key = InputKey::R},
    {.name = "S", .key = InputKey::S},
    {.name = "T", .key = InputKey::T},
    {.name = "U", .key = InputKey::U},
    {.name = "V", .key = InputKey::V},
    {.name = "W", .key = InputKey::W},
    {.name = "X", .key = InputKey::X},
    {.name = "Y", .key = InputKey::Y},
    {.name = "Z", .key = InputKey::Z},
    {.name = "Digit0", .key = InputKey::Digit0},
    {.name = "Digit1", .key = InputKey::Digit1},
    {.name = "Digit2", .key = InputKey::Digit2},
    {.name = "Digit3", .key = InputKey::Digit3},
    {.name = "Digit4", .key = InputKey::Digit4},
    {.name = "Digit5", .key = InputKey::Digit5},
    {.name = "Digit6", .key = InputKey::Digit6},
    {.name = "Digit7", .key = InputKey::Digit7},
    {.name = "Digit8", .key = InputKey::Digit8},
    {.name = "Digit9", .key = InputKey::Digit9},
    {.name = "Space", .key = InputKey::Space},
    {.name = "Enter", .key = InputKey::Enter},
    {.name = "Escape", .key = InputKey::Escape},
    {.name = "Tab", .key = InputKey::Tab},
    {.name = "F1", .key = InputKey::F1},
    {.name = "ArrowLeft", .key = InputKey::ArrowLeft},
    {.name = "ArrowRight", .key = InputKey::ArrowRight},
    {.name = "ArrowUp", .key = InputKey::ArrowUp},
    {.name = "ArrowDown", .key = InputKey::ArrowDown},
    {.name = "ShiftLeft", .key = InputKey::ShiftLeft},
    {.name = "ControlLeft", .key = InputKey::ControlLeft},
    {.name = "MouseLeft", .key = InputKey::MouseLeft},
    {.name = "MouseRight", .key = InputKey::MouseRight},
    {.name = "MouseMiddle", .key = InputKey::MouseMiddle},
}};

namespace {

[[nodiscard]] char lower(char character) {
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

[[nodiscard]] bool equals_ignoring_ascii_case(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (lower(left[index]) != lower(right[index])) {
            return false;
        }
    }
    return true;
}

}  // namespace

bool is_mouse_button(InputKey key) {
    return key == InputKey::MouseLeft || key == InputKey::MouseRight || key == InputKey::MouseMiddle;
}

std::string_view input_key_name(InputKey key) {
    // The table is in enum order (a test checks it), so the enum value is the index.
    return input_key_names.at(static_cast<std::size_t>(key)).name;
}

std::string_view input_key_display_name(InputKey key) {
    switch (key) {
        case InputKey::ArrowLeft:
            return "Left Arrow";
        case InputKey::ArrowRight:
            return "Right Arrow";
        case InputKey::ArrowUp:
            return "Up Arrow";
        case InputKey::ArrowDown:
            return "Down Arrow";
        case InputKey::ShiftLeft:
            return "Left Shift";
        case InputKey::ControlLeft:
            return "Left Ctrl";
        case InputKey::MouseLeft:
            return "Left Mouse";
        case InputKey::MouseRight:
            return "Right Mouse";
        case InputKey::MouseMiddle:
            return "Middle Mouse";
        case InputKey::Escape:
            return "Esc";
        default: {
            std::string_view name = input_key_name(key);
            if (name.starts_with("Digit")) {
                name.remove_prefix(5);
            }
            return name;
        }
    }
}

std::expected<InputKey, std::string> parse_input_key(std::string_view name) {
    for (const InputKeyName& entry : input_key_names) {
        if (equals_ignoring_ascii_case(entry.name, name)) {
            return entry.key;
        }
    }
    std::string message = "unknown key `" + std::string(name) + "`; keys: ";
    for (std::size_t index = 0; index < input_key_names.size(); ++index) {
        message += index == 0 ? "" : ", ";
        message += input_key_names[index].name;
    }
    return std::unexpected(message);
}

}  // namespace retreat::engine_api
