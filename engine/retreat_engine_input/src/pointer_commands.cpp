// Scripted mouse and keyboard as events (port of pointer_input.rs): `input.pointer_move|pointer_press|
// pointer_release|type_keys|press_key` queue the same events a device does, so everything after the platform runs as
// for a player. They need a window (headless there is nothing the pointer can be over). `input.pointer_move_to
// <element>` is the UI's (retreat_engine_ui), through queue_script_pointer.
#include <optional>
#include <string>
#include <utility>

#include "input_systems.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_input/input.hpp"

namespace retreat::engine_input {

using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::InputKey;
using engine_api::World;

namespace {

[[nodiscard]] std::expected<void, CommandError> require_window(World& world, const CommandArgs& args) {
    if (!world.resource<const PointerFacts>().has_window) {
        return std::unexpected(args.failure(
            "there is no primary window, so a real pointer or key cannot reach the game; run the script in a window "
            "(without --headless)"));
    }
    return {};
}

void queue(World& world, InputEvent event) {
    world.resource<PendingInputEvents>().events.push_back(std::move(event));
}

CommandResult pointer_move_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto x = args.parse<float>(0, "x");
    if (!x) {
        return std::unexpected(x.error());
    }
    const auto y = args.parse<float>(1, "y");
    if (!y) {
        return std::unexpected(y.error());
    }
    if (const auto window = require_window(world, args); !window) {
        return std::unexpected(window.error());
    }
    queue_script_pointer(world, *x, *y);
    return CommandOutcome::proceed();
}

// The mouse button the optional argument names (default left).
[[nodiscard]] std::expected<InputKey, CommandError> parse_button(const CommandArgs& args) {
    const auto rest = args.rest(0);
    if (rest.size() > 1) {
        return std::unexpected(args.failure("expected at most one button: left, right or middle"));
    }
    if (rest.empty() || rest.front() == "left") {
        return InputKey::MouseLeft;
    }
    if (rest.front() == "right") {
        return InputKey::MouseRight;
    }
    if (rest.front() == "middle") {
        return InputKey::MouseMiddle;
    }
    return std::unexpected(args.failure("`" + rest.front() + "` is not a mouse button; use left, right or middle"));
}

template <bool down>
CommandResult button_command(World& world, const CommandArgs& args) {
    const auto button = parse_button(args);
    if (!button) {
        return std::unexpected(button.error());
    }
    if (const auto window = require_window(world, args); !window) {
        return std::unexpected(window.error());
    }
    if (!world.resource<const ScriptPointer>().position) {
        return std::unexpected(args.failure(
            "the pointer has not moved yet, so it is over nothing; use input.pointer_move or input.pointer_move_to "
            "first"));
    }
    queue(world, key_event(*button, down));
    return CommandOutcome::proceed();
}

// The key a script's character presses; nullopt when it cannot be typed.
std::optional<InputKey> key_for_character(char character) {
    if (character == ' ') {
        return InputKey::Space;
    }
    const auto offset = [](InputKey first, int by) { return static_cast<InputKey>(static_cast<int>(first) + by); };
    if (character >= 'a' && character <= 'z') {
        return offset(InputKey::A, character - 'a');
    }
    if (character >= 'A' && character <= 'Z') {
        return offset(InputKey::A, character - 'A');
    }
    if (character >= '0' && character <= '9') {
        return offset(InputKey::Digit0, character - '0');
    }
    return std::nullopt;
}

CommandResult type_keys_command(World& world, const CommandArgs& args) {
    std::string text;
    for (const std::string& word : args.rest(0)) {
        text += (text.empty() ? "" : " ") + word;
    }
    if (text.empty()) {
        return std::unexpected(args.failure("nothing to type; give the text after the command"));
    }
    if (const auto window = require_window(world, args); !window) {
        return std::unexpected(window.error());
    }
    for (const char character : text) {
        if (!key_for_character(character)) {
            return std::unexpected(args.failure("`" + std::string(1, character) +
                                                "` cannot be typed by a script; use letters, digits and spaces"));
        }
    }
    for (const char character : text) {
        const std::optional<InputKey> key = key_for_character(character);
        if (key) {
            queue(world, key_event(*key, true));
            queue(world, text_event(std::string(1, character)));
            queue(world, key_event(*key, false));
        }
    }
    return CommandOutcome::proceed();
}

CommandResult press_key_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "key");
    if (!name) {
        return std::unexpected(name.error());
    }
    std::optional<InputKey> key;
    if (*name == "Enter") {
        key = InputKey::Enter;
    } else if (*name == "Escape") {
        key = InputKey::Escape;
    } else if (*name == "Tab") {
        key = InputKey::Tab;
    } else if (*name != "Backspace") {
        return std::unexpected(args.failure("`" + *name +
                                            "` is not a key input.press_key knows; use Enter, Escape, Backspace or "
                                            "Tab (letters and digits: input.type_keys)"));
    }
    if (const auto window = require_window(world, args); !window) {
        return std::unexpected(window.error());
    }
    queue(world, key ? key_event(*key, true) : edit_key_event(EditKey::Backspace, true));
    // Enter and Tab also type their character, as a keyboard does.
    if (key == InputKey::Enter || key == InputKey::Tab) {
        queue(world, text_event(key == InputKey::Enter ? "\r" : "\t"));
    }
    queue(world, key ? key_event(*key, false) : edit_key_event(EditKey::Backspace, false));
    return CommandOutcome::proceed();
}

}  // namespace

void queue_script_pointer(World& world, float x, float y) {
    // No movement (dx/dy): mouse look is device motion only (`input.look` in scripts), as in the Rust build.
    queue(world, PointerMoveEvent{.x = x, .y = y, .dx = 0.0F, .dy = 0.0F});
    world.resource<ScriptPointer>().position = std::make_pair(x, y);
}

void install_pointer_commands(engine_api::App& app) {
    using engine_api::register_command;
    register_command(app, "input.pointer_move", "input.pointer_move <x> <y>", &pointer_move_command);
    register_command(app, "input.pointer_press", "input.pointer_press [left|right|middle]", &button_command<true>);
    register_command(app, "input.pointer_release", "input.pointer_release [left|right|middle]", &button_command<false>);
    register_command(app, "input.type_keys", "input.type_keys <text...>", &type_keys_command);
    register_command(app, "input.press_key", "input.press_key <Enter|Escape|Backspace|Tab>", &press_key_command);
}

}  // namespace retreat::engine_input
