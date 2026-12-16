#include "retreat_engine_input/input.hpp"

#include <string>
#include <variant>

#include "input_systems.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_core/command_dispatch.hpp"
#include "retreat_engine_core/command_script.hpp"

namespace retreat::engine_input {

using engine_api::AnalogInput;
using engine_api::CursorCapture;
using engine_api::InputActions;
using engine_api::InputKey;
using engine_api::KeyCapture;
using engine_api::Schedule;
using engine_api::World;

namespace {

void apply_event(InputState& state, const KeyEvent& event) {
    if (event.right_shift) {
        state.right_shift_down = event.down;
    }
    if (event.repeat || !event.key) {
        return;
    }
    if (event.down) {
        state.press(*event.key);
    } else {
        state.release(*event.key);
    }
}
void apply_event(InputState& /*state*/, const TextEvent& /*event*/) {}
void apply_event(InputState& state, const PointerMoveEvent& event) {
    state.pointer = std::make_pair(event.x, event.y);
    state.motion_x += event.dx;
    state.motion_y += event.dy;
}
void apply_event(InputState& /*state*/, const WheelEvent& /*event*/) {}
void apply_event(InputState& state, const FocusLostEvent& /*event*/) {
    state.down.clear();
    state.right_shift_down = false;
    state.focus_lost = true;
}

void apply_events(World& world) {
    auto& pending = world.resource<PendingInputEvents>().events;
    auto& state = world.resource<InputState>();
    state.events = std::move(pending);
    pending.clear();
    state.motion_x = 0.0F;
    state.motion_y = 0.0F;
    state.focus_lost = false;
    for (const InputEvent& event : state.events) {
        std::visit([&state](const auto& concrete) { apply_event(state, concrete); }, event);
    }
}

void capture_mouse_presses_on_ui(World& world) {
    const auto& state = world.resource<const InputState>();
    auto& captured = world.resource<UiCapturedKeys>().keys;
    // A tap (down and up in one frame) stays captured until the frame ends.
    std::erase_if(captured,
                  [&state](InputKey key) { return !state.down.contains(key) && !state.just_pressed.contains(key); });
    if (world.resource<const InputGate>().pointer_over_ui) {
        for (const InputKey key : state.just_pressed) {
            if (engine_api::is_mouse_button(key)) {
                captured.insert(key);
            }
        }
    }
}

void apply_cursor(World& world, bool lost_focus) {
    const auto& state = world.resource<const InputState>();
    const auto& facts = world.resource<const PointerFacts>();
    bool clicked = false;
    const auto& captured = world.resource<const UiCapturedKeys>().keys;
    for (const InputKey key : state.just_pressed) {
        clicked = clicked || (engine_api::is_mouse_button(key) && !captured.contains(key));
    }
    auto& cursor = world.resource<CursorCapture>();
    const CursorStep step = next_cursor_state(cursor, facts.has_window, facts.locked, lost_focus, clicked);
    cursor = step.state;
    auto& request = world.resource<CursorRequest>();
    request.lock = facts.has_window && step.state.wanted;
    request.ask_again = request.ask_again || step.ask_again;
}

void cursor_first(World& world) {
    const auto& state = world.resource<const InputState>();
    apply_cursor(world, state.focus_lost);
    if (world.resource<const CursorCapture>().captured && (state.motion_x != 0.0F || state.motion_y != 0.0F)) {
        world.resource<AnalogInput>().add_look({state.motion_x, state.motion_y});
    }
}

void cursor_last(World& world) {
    apply_cursor(world, world.resource<const InputState>().focus_lost);
}

// Also captures here: `input.key_down` presses inside the tick, after PreUpdate ran.
void update_held(World& world) {
    capture_mouse_presses_on_ui(world);
    const auto& state = world.resource<const InputState>();
    const auto& gate = world.resource<const InputGate>();
    const auto& captured = world.resource<const UiCapturedKeys>().keys;
    // While a new binding is being captured the keys belong to the capture.
    const bool blocked = gate.typing || gate.hold_all || world.resource<const KeyCapture>().waiting_for().has_value();
    world.resource<InputActions>().update_held(
        [&](InputKey key) { return !blocked && !captured.contains(key) && state.down.contains(key); });
}

// A replayed tick leaves AnalogInput alone, so movement collected this frame is not swallowed by the replay.
void update_analog(World& world) {
    if (world.resource<const engine_api::TickContext>().kind == engine_api::TickKind::Replay) {
        return;
    }
    const auto& actions = world.resource<const InputActions>();
    world.resource<AnalogInput>().update([&actions](const std::string& id) { return actions.is_held(id); });
}

// Runs the command of every action whose bound key went down this frame, once per action, in action-id order.
void dispatch_pressed_actions(World& world) {
    const auto& gate = world.resource<const InputGate>();
    if (gate.hold_all || gate.typing) {
        return;
    }
    const auto& state = world.resource<const InputState>();
    auto& capture = world.resource<KeyCapture>();
    // A key pressed while a binding is captured is the new binding, not input. `just_pressed` is ordered by
    // InputKey, the order of input_key_names.
    if (capture.waiting_for()) {
        if (!state.just_pressed.empty()) {
            capture.press(*state.just_pressed.begin());
        }
        return;
    }
    const auto& actions = world.resource<const InputActions>();
    std::set<std::string> to_run;
    for (const InputKey key : state.just_pressed) {
        if (world.resource<const UiCapturedKeys>().keys.contains(key) ||
            (gate.pointer_over_ui && engine_api::is_mouse_button(key))) {
            continue;
        }
        for (std::string& id : actions.actions_for_key(key)) {
            to_run.insert(std::move(id));
        }
    }
    // Collected first: a command may change bindings.
    std::vector<std::pair<std::string, std::string>> lines;
    for (const std::string& id : to_run) {
        if (auto line = actions.command_line(id)) {
            lines.emplace_back(id, *std::move(line));
        }
    }
    for (const auto& [id, line] : lines) {
        engine_core::dispatch_command_line(world, "input action `" + id + "`", line);
    }
}

void release_tapped_keys(World& world) {
    auto& pending = world.resource<PendingKeyReleases>().keys;
    for (const InputKey key : pending) {
        world.resource<InputState>().release(key);
    }
    pending.clear();
}

// A tap is down for one tick: a slow frame runs several ticks, and a key released only with the frame would be held
// in all of them (one click, two or three shots). A replayed tick repeats old input, so it releases nothing.
void release_tapped_after_tick(World& world) {
    if (world.resource<const engine_api::TickContext>().kind != engine_api::TickKind::Replay) {
        release_tapped_keys(world);
    }
}

// Paused: no tick will come, so the frame releases. A running clock keeps the key for the next tick, also through
// frames that run none.
void release_tapped_while_paused(World& world) {
    if (world.resource<const engine_api::VirtualTime>().paused()) {
        release_tapped_keys(world);
    }
}

void end_frame(World& world) {
    world.resource<InputState>().just_pressed.clear();
}

// Every action's command and every axis's actions exist. At start-up, after every plugin registered.
void check_actions(World& world) {
    const auto& actions = world.resource<const InputActions>();
    const auto& registry = world.resource<const engine_api::CommandRegistry>();
    const auto unknown =
        actions.actions_with_unknown_commands([&registry](const std::string& id) { return registry.contains(id); });
    if (!unknown.empty()) {
        std::string all;
        for (const auto& [action, command] : unknown) {
            all.append(all.empty() ? "" : ", ").append(action).append(" -> ").append(command);
        }
        throw engine_api::FatalError("input action `" + unknown.front().first + "` runs command `" +
                                     unknown.front().second +
                                     "`, which no plugin registered; register the command (register_command) or fix "
                                     "the action's command_line. All such actions: " +
                                     all);
    }
    for (const engine_api::InputAxis& axis : world.resource<const AnalogInput>().declared_axes()) {
        for (const std::string& action : {axis.negative_action, axis.positive_action}) {
            if (!actions.contains(action)) {
                throw engine_api::FatalError("input axis `" + axis.id + "` uses action `" + action +
                                             "`, which no plugin registered; register it (register_action) or fix "
                                             "the axis");
            }
        }
    }
}

void install_once(engine_api::App& app) {
    using engine_api::system_desc;
    World& world = app.world();
    world.init_resource<InputActions>();
    world.init_resource<AnalogInput>();
    world.init_resource<KeyCapture>();
    world.init_resource<CursorCapture>();
    world.init_resource<PendingInputEvents>();
    world.init_resource<InputState>();
    world.init_resource<InputGate>();
    world.init_resource<PointerFacts>();
    world.init_resource<CursorRequest>();
    world.init_resource<PendingKeyReleases>();
    world.init_resource<UiCapturedKeys>();
    world.init_resource<ScriptPointer>();
    engine_api::add_input_contract(app);

    const std::string actions_set(engine_api::input_actions_set);
    const std::string gate_set(input_ui_gate_set);
    app.declare_set(Schedule::PreUpdate, engine_api::set_desc(gate_set, {"input.apply_events"}));
    app.add_system(Schedule::Startup, system_desc("input.check_actions", &check_actions));
    app.add_system(Schedule::PreUpdate, system_desc("input.apply_events", &apply_events));
    app.add_system(Schedule::PreUpdate, system_desc("input.capture_ui", &capture_mouse_presses_on_ui, {gate_set}));
    app.add_system(Schedule::PreUpdate, system_desc("input.cursor", &cursor_first, {"input.capture_ui"}));
    app.add_system(Schedule::FixedUpdate,
                   system_desc("input.update_held", &update_held, {std::string(engine_core::command_script_set)}, {},
                               {actions_set}));
    app.add_system(Schedule::FixedUpdate,
                   system_desc("input.update_analog", &update_analog, {"input.update_held"}, {}, {actions_set}));
    app.add_system(Schedule::Update, system_desc("input.dispatch", &dispatch_pressed_actions));
    app.add_system(Schedule::Update,
                   system_desc("input.release_tapped_paused", &release_tapped_while_paused, {"input.dispatch"}));
    app.add_system(Schedule::FixedLast, system_desc("input.release_tapped", &release_tapped_after_tick));
    app.add_system(Schedule::Last, system_desc("input.cursor_last", &cursor_last));
    app.add_system(Schedule::Last, system_desc("input.end_frame", &end_frame, {"input.cursor_last"}));

    install_key_commands(app);
    install_analog_commands(app);
    install_pointer_commands(app);
}

}  // namespace

CursorStep next_cursor_state(CursorCapture before, bool has_window, std::optional<bool> locked, bool lost_focus,
                             bool clicked) {
    if (!has_window) {
        return CursorStep{.state = CursorCapture{.wanted = before.wanted, .captured = before.wanted},
                          .ask_again = false};
    }
    const bool lock_taken_away = before.captured && locked == false;
    const bool wanted = before.wanted && !lost_focus && !lock_taken_away;
    const bool captured = wanted && locked.value_or(true);
    return CursorStep{.state = CursorCapture{.wanted = wanted, .captured = captured},
                      .ask_again = wanted && !captured && clicked};
}

void install_input(engine_api::App& app) {
    app.install("engine.input", &install_once);
}

}  // namespace retreat::engine_input
