// The engine side of input (port of retreat_engine/src/input_actions.rs, analog_input.rs, pointer_input.rs). It has
// no platform code: the platform pushes InputEvents into PendingInputEvents and writes PointerFacts, and applies
// CursorRequest to the window.
//
// One frame:
//   PreUpdate  input.apply_events   the queued events become InputState (keys down and just pressed, this frame's
//                                   events for the UI, mouse movement)
//              set input.ui_gate    the UI writes InputGate here (pointer over a widget, a field has the focus)
//              input.capture_ui     a mouse press over the UI belongs to the UI until released
//              input.cursor         cursor capture rule; movement becomes AnalogInput while captured
//   FixedUpdate (set input.actions, after the script line) held state, then analog axes and look
//   Update     input.dispatch       a key that went down runs its actions' commands; then tapped keys release
//   Last       input.cursor_last    cursor capture again (commands of this frame), then input.end_frame forgets
//                                   what was just pressed
//
// Two ways in, as in the Rust build: `input.key_down|key_up|tap` change the key state at once (held in the same
// tick, pressed for this frame's dispatch); events (a real device, and `input.pointer_*`, `type_keys`, `press_key`)
// are queued and applied at the start of the NEXT frame, so a script gives each step its own line.
#pragma once

#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/analog_input.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_input/input_events.hpp"

namespace retreat::engine_input {

// The set the UI's gate writers belong to (Schedule::PreUpdate, after the events are applied).
inline constexpr std::string_view input_ui_gate_set = "input.ui_gate";

// Events waiting for the next frame. A resource.
struct PendingInputEvents {
    std::vector<InputEvent> events;
};

// What the devices did. A resource.
struct InputState {  // NOLINT(bugprone-exception-escape): moving a std::set or std::map may allocate
    std::set<engine_api::InputKey> down;
    // Went down since the last frame ended.
    std::set<engine_api::InputKey> just_pressed;
    // The events applied this frame, in order (for the UI).
    std::vector<InputEvent> events;
    // Raw mouse movement of this frame's events.
    float motion_x = 0.0F;
    float motion_y = 0.0F;
    // Where the pointer is, in logical window pixels, once it moved.
    std::optional<std::pair<float, float>> pointer;
    bool focus_lost = false;
    // The right Shift key, which is no `InputKey` (nothing binds it); a Shift-click takes either.
    bool right_shift_down = false;

    // A key going down: `just_pressed` only when it was up.
    void press(engine_api::InputKey key) {
        if (down.insert(key).second) {
            just_pressed.insert(key);
        }
    }
    void release(engine_api::InputKey key) {
        down.erase(key);
    }
};

// Who owns the input instead of the game. The ONE place for it: the UI and the art streaming write it (set
// input.ui_gate); nothing else keeps a copy. A resource.
struct InputGate {
    // A text field has the keyboard focus: no action runs, none is held.
    bool typing = false;
    // The pointer is over a button or field: a mouse press there runs and holds no action.
    bool pointer_over_ui = false;
    // Nothing may act (the art of the player's place is loading).
    bool hold_all = false;
};

// Keys and mouse buttons whose press belonged to the UI (a button under the pointer, a focused text field): until
// released they run and hold no action, so clicking an item never also swings the weapon, and the Enter that
// submits a field never also runs Enter's action. A resource.
struct UiCapturedKeys {  // NOLINT(bugprone-exception-escape): moving a std::set or std::map may allocate
    std::set<engine_api::InputKey> keys;
};

// Facts only the platform knows. A resource.
struct PointerFacts {
    // There is a window a pointer can be over (false headless).
    bool has_window = false;
    // Whether the pointer is really locked to the window now; nullopt: the platform grants every request (native).
    std::optional<bool> locked;
};

// What the platform should do with the cursor. A resource; the platform clears `ask_again` after acting.
struct CursorRequest {
    // Lock and hide the cursor.
    bool lock = false;
    // Ask the platform for the lock again (a browser grants it only after a click).
    bool ask_again = false;
};

struct CursorStep {
    engine_api::CursorCapture state;
    bool ask_again = false;
};

// The cursor rule. `locked` is what the platform reports, `lost_focus` that the window lost focus, `clicked` that a
// mouse button went down.
[[nodiscard]] CursorStep next_cursor_state(engine_api::CursorCapture before, bool has_window,
                                           std::optional<bool> locked, bool lost_focus, bool clicked);

// Queues a pointer movement to (x, y) as `input.pointer_move` does, so a press may follow. For commands that name
// a place another way (the UI's `input.pointer_move_to`).
void queue_script_pointer(engine_api::World& world, float x, float y);

// Installs input (install id `engine.input`): the resources, the systems above, the `input.*` commands and their
// asserts, and the start-up check that every action's command and every axis's actions exist. Requires
// install_engine_commands.
void install_input(engine_api::App& app);

}  // namespace retreat::engine_input
