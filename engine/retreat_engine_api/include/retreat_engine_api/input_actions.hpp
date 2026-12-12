// Input mapping: named actions bound to keys and mouse buttons, in data (port of
// retreat_engine_api/src/input_actions.rs).
//
// A module declares actions with register_action: an id (`jump`), the command line a press runs (`player.jump`) and
// default keys. A press dispatches that line through the command registry, exactly as a script line or a button
// would. Bindings are data (`input.bind`, `input.unbind`, set_keys), which is what a keybindings module saves and
// restores (keys/default_keys/set_keys and KeyCapture are its hooks).
//
// Two ways to read input:
//  - one-shot: the action's command runs once when a bound key goes down (the engine does it);
//  - held: InputActions::is_held. Read it from a FixedUpdate system ordered after the set `input.actions`.
#pragma once

#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/input_key.hpp"

namespace retreat::engine_api {

// The FixedUpdate set in which the engine computes held state and analog input (after the tick's script line).
inline constexpr std::string_view input_actions_set = "input.actions";

// The `command_line` of an action that runs no command and is only read as held.
inline constexpr std::string_view held_only = "";

struct InputAction {
    // Unique id, one word (`jump`, `orbit_left`).
    std::string id;
    // Run when a bound key goes down, or held_only. Its command must be registered by the time the app starts.
    std::string command_line;
    // Keys bound until `input.bind` / `input.unbind` change them.
    std::vector<InputKey> default_keys;
};

// Every action of the app (a resource).
class InputActions {  // NOLINT(bugprone-exception-escape): moving a std::set or std::map may allocate
public:
    // FatalError when the id is empty, has spaces or is registered twice.
    void add(InputAction action);

    // All action ids, sorted.
    [[nodiscard]] std::vector<std::string> ids() const;
    [[nodiscard]] bool contains(std::string_view id) const;
    // The command line an action runs; nullopt for an unknown id or a held_only action.
    [[nodiscard]] std::optional<std::string> command_line(std::string_view id) const;
    // The keys bound to an action, in key order. Empty for an unknown id.
    [[nodiscard]] std::vector<InputKey> keys(std::string_view id) const;
    // The keys the module declared. Empty for an unknown id.
    [[nodiscard]] std::vector<InputKey> default_keys(std::string_view id) const;
    // Whether a bound key was down as of the last tick's `input.actions`. False for an unknown id.
    [[nodiscard]] bool is_held(std::string_view id) const;

    // Binds one more key. Several actions may share a key: a press runs all of them, in action-id order.
    [[nodiscard]] std::expected<void, std::string> bind(std::string_view id, InputKey key);
    // Removes a binding; fails when the action does not have that key.
    [[nodiscard]] std::expected<void, std::string> unbind(std::string_view id, InputKey key);
    // Replaces every key of an action (an empty list unbinds it).
    [[nodiscard]] std::expected<void, std::string> set_keys(std::string_view id, const std::vector<InputKey>& keys);

    // The keys as a player reads them: `W / Up Arrow`, or `unbound`.
    [[nodiscard]] std::string key_label(std::string_view id) const;
    // The key names for messages: `W, ArrowUp` or `(none)`.
    [[nodiscard]] std::string key_names(std::string_view id) const;
    // The actions bound to `key`, sorted.
    [[nodiscard]] std::vector<std::string> actions_for_key(InputKey key) const;

    // Recomputes every held state. The engine calls it once per tick.
    template <class IsDown>
    void update_held(const IsDown& is_key_down) {
        for (auto& [id, entry] : actions_) {
            entry.held = false;
            for (const InputKey key : entry.keys) {
                entry.held = entry.held || is_key_down(key);
            }
        }
    }

    // (action id, command id) of every action whose command `is_registered` rejects: the engine's start-up check.
    template <class IsRegistered>
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> actions_with_unknown_commands(
        const IsRegistered& is_registered) const {
        std::vector<std::pair<std::string, std::string>> unknown;
        for (const auto& [id, entry] : actions_) {
            if (entry.command_line == held_only) {
                continue;
            }
            std::string command = first_word(entry.command_line);
            if (!is_registered(command)) {
                unknown.emplace_back(id, std::move(command));
            }
        }
        return unknown;
    }

private:
    struct Entry {  // NOLINT(bugprone-exception-escape): moving a std::set or std::map may allocate
        std::string command_line;
        std::set<InputKey> keys;
        std::vector<InputKey> default_keys;
        bool held = false;
    };

    [[nodiscard]] static std::string first_word(std::string_view line);
    [[nodiscard]] std::expected<Entry*, std::string> entry_mut(std::string_view id);

    std::map<std::string, Entry, std::less<>> actions_;
};

// What a UI label writes to show the keys of an action: `Extract [{key:extraction_use}]`.
inline constexpr std::string_view key_label_prefix = "{key:";
// What a `{key:<action>}` label shows while KeyCapture waits for that action's new key.
inline constexpr std::string_view key_capture_label = "...";

// The action ids named by `{key:<action>}` placeholders in `text`.
[[nodiscard]] std::vector<std::string> key_label_actions(std::string_view text);

// "The next key press is a new binding, not input" (a resource). While it waits the engine runs and holds no action,
// and the next key or button down is the result. Escape cancels, so it can never be bound this way.
class KeyCapture {
public:
    // Waits for the new key of `action` (replaces an earlier wait).
    void start(std::string_view action) {
        waiting_ = std::string(action);
        result_.reset();
    }
    void cancel() {
        waiting_.reset();
        result_.reset();
    }
    // The action waiting for a key.
    [[nodiscard]] const std::optional<std::string>& waiting_for() const {
        return waiting_;
    }
    // Called by the engine with a key that went down while waiting.
    void press(InputKey key) {
        if (waiting_.has_value() && key != InputKey::Escape) {
            result_ = std::make_pair(*waiting_, key);
        }
        waiting_.reset();
    }
    [[nodiscard]] bool has_result() const {
        return result_.has_value();
    }
    // The captured (action, key), once.
    [[nodiscard]] std::optional<std::pair<std::string, InputKey>> take_result() {
        return std::exchange(result_, std::nullopt);
    }

private:
    std::optional<std::string> waiting_;
    std::optional<std::pair<std::string, InputKey>> result_;
};

// `text` with every `{key:<action>}` replaced by the action's keys.
[[nodiscard]] std::string expand_key_labels(std::string_view text, const InputActions& actions,
                                            const KeyCapture& capture);

// Declares the set `input.actions` (once per app). register_action, register_axis and the engine's input call it; a
// module that only orders against the set calls it itself.
void add_input_contract(App& app);

// Declares an action (and the input contract).
void register_action(App& app, InputAction action);

}  // namespace retreat::engine_api
