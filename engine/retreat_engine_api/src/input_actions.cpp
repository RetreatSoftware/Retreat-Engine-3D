#include "retreat_engine_api/input_actions.hpp"

#include <algorithm>

#include "retreat_engine_api/error.hpp"

namespace retreat::engine_api {

namespace {

[[nodiscard]] bool is_one_word(std::string_view id) {
    return !id.empty() && std::ranges::none_of(id, [](char character) {
        return character == ' ' || character == '\t' || character == '\n' || character == '\r';
    });
}

[[nodiscard]] std::string join(const std::vector<std::string>& parts, std::string_view separator) {
    std::string out;
    for (const std::string& part : parts) {
        out += out.empty() ? "" : std::string(separator);
        out += part;
    }
    return out;
}

// A second App::install of one id is an error, so "once" is remembered in the World.
struct InputContractDeclared {};

}  // namespace

void InputActions::add(InputAction action) {
    if (!is_one_word(action.id)) {
        throw FatalError("register_action: invalid action id `" + action.id + "`; an id is one word like `jump`");
    }
    if (actions_.contains(action.id)) {
        throw FatalError("register_action: action `" + action.id +
                         "` is registered twice; action ids must be unique (search the code for `\"" + action.id +
                         "\"`)");
    }
    Entry entry;
    entry.command_line = std::move(action.command_line);
    entry.keys = std::set<InputKey>(action.default_keys.begin(), action.default_keys.end());
    entry.default_keys = std::move(action.default_keys);
    actions_.emplace(std::move(action.id), std::move(entry));
}

std::vector<std::string> InputActions::ids() const {
    std::vector<std::string> out;
    out.reserve(actions_.size());
    for (const auto& [id, entry] : actions_) {
        out.push_back(id);
    }
    return out;
}

bool InputActions::contains(std::string_view id) const {
    return actions_.find(id) != actions_.end();
}

std::optional<std::string> InputActions::command_line(std::string_view id) const {
    const auto found = actions_.find(id);
    if (found == actions_.end() || found->second.command_line == held_only) {
        return std::nullopt;
    }
    return found->second.command_line;
}

std::vector<InputKey> InputActions::keys(std::string_view id) const {
    const auto found = actions_.find(id);
    if (found == actions_.end()) {
        return {};
    }
    return {found->second.keys.begin(), found->second.keys.end()};
}

std::vector<InputKey> InputActions::default_keys(std::string_view id) const {
    const auto found = actions_.find(id);
    return found == actions_.end() ? std::vector<InputKey>{} : found->second.default_keys;
}

bool InputActions::is_held(std::string_view id) const {
    const auto found = actions_.find(id);
    return found != actions_.end() && found->second.held;
}

std::expected<InputActions::Entry*, std::string> InputActions::entry_mut(std::string_view id) {
    const auto found = actions_.find(id);
    if (found == actions_.end()) {
        return std::unexpected("no action `" + std::string(id) + "`; actions: " + join(ids(), ", "));
    }
    return &found->second;
}

std::expected<void, std::string> InputActions::bind(std::string_view id, InputKey key) {
    const auto entry = entry_mut(id);
    if (!entry) {
        return std::unexpected(entry.error());
    }
    (*entry)->keys.insert(key);
    return {};
}

std::expected<void, std::string> InputActions::unbind(std::string_view id, InputKey key) {
    const auto entry = entry_mut(id);
    if (!entry) {
        return std::unexpected(entry.error());
    }
    if ((*entry)->keys.erase(key) == 0) {
        return std::unexpected("action `" + std::string(id) + "` is not bound to `" + std::string(input_key_name(key)) +
                               "`; its keys: " + key_names(id));
    }
    return {};
}

std::expected<void, std::string> InputActions::set_keys(std::string_view id, const std::vector<InputKey>& keys) {
    const auto entry = entry_mut(id);
    if (!entry) {
        return std::unexpected(entry.error());
    }
    (*entry)->keys = std::set<InputKey>(keys.begin(), keys.end());
    return {};
}

std::string InputActions::key_label(std::string_view id) const {
    std::vector<std::string> names;
    for (const InputKey key : keys(id)) {
        names.emplace_back(input_key_display_name(key));
    }
    return names.empty() ? "unbound" : join(names, " / ");
}

std::string InputActions::key_names(std::string_view id) const {
    std::vector<std::string> names;
    for (const InputKey key : keys(id)) {
        names.emplace_back(input_key_name(key));
    }
    return names.empty() ? "(none)" : join(names, ", ");
}

std::vector<std::string> InputActions::actions_for_key(InputKey key) const {
    std::vector<std::string> out;
    for (const auto& [id, entry] : actions_) {
        if (entry.keys.contains(key)) {
            out.push_back(id);
        }
    }
    return out;
}

std::string InputActions::first_word(std::string_view line) {
    const std::size_t start = line.find_first_not_of(" \t\n\r");
    if (start == std::string_view::npos) {
        return {};
    }
    const std::size_t end = line.find_first_of(" \t\n\r", start);
    return std::string(line.substr(start, end == std::string_view::npos ? end : end - start));
}

std::vector<std::string> key_label_actions(std::string_view text) {
    std::vector<std::string> out;
    for (std::size_t start = text.find(key_label_prefix); start != std::string_view::npos;
         start = text.find(key_label_prefix, start)) {
        start += key_label_prefix.size();
        const std::size_t end = text.find('}', start);
        const std::size_t next = text.find(key_label_prefix, start);
        if (end != std::string_view::npos && end < next) {
            out.emplace_back(text.substr(start, end - start));
        }
    }
    return out;
}

std::string expand_key_labels(std::string_view text, const InputActions& actions, const KeyCapture& capture) {
    std::string expanded(text);
    for (const std::string& id : key_label_actions(text)) {
        const std::string shown = capture.waiting_for() == id ? std::string(key_capture_label) : actions.key_label(id);
        const std::string placeholder = std::string(key_label_prefix) + id + "}";
        for (std::size_t at = expanded.find(placeholder); at != std::string::npos;
             at = expanded.find(placeholder, at + shown.size())) {
            expanded.replace(at, placeholder.size(), shown);
        }
    }
    return expanded;
}

void add_input_contract(App& app) {
    if (app.world().try_resource<InputContractDeclared>() == nullptr) {
        app.insert_resource(InputContractDeclared{});
        app.declare_set(Schedule::FixedUpdate, set_desc(std::string(input_actions_set)));
    }
}

void register_action(App& app, InputAction action) {
    add_input_contract(app);
    app.world().init_resource<InputActions>().add(std::move(action));
}

}  // namespace retreat::engine_api
