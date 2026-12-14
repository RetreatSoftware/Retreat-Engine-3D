// Text fields and click focus (port of ui_text_fields.rs). The model (UiTextFields) is the one truth for what a
// field holds and which has the focus; RmlUi only draws it, so an app that draws nothing behaves the same. While a
// field has the focus InputGate::typing is set and every key that goes down stays the UI's until it is released
// (UiCapturedKeys), so the Enter that submits never also runs an action.
#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "retreat_engine_api/analog_input.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/ui_grid.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_core/command_dispatch.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_input/input.hpp"
#include "retreat_engine_ui/ui.hpp"
#include "state.hpp"
#include "text_edit.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::InputKey;
using engine_api::UiPanels;
using engine_api::UiRect;
using engine_api::UiTextField;
using engine_api::UiTextFields;
using engine_api::UiVec2;
using engine_api::World;

using FieldId = std::pair<std::string, std::string>;  // (panel, field)

struct ShownField {
    FieldId id;
    UiTextField field;
    UiRect rect;
};

UiVec2 viewport_of(World& world) {
    const auto& state = world.resource<const UiState>();
    return {static_cast<float>(state.width), static_cast<float>(state.height)};
}

std::optional<ShownField> shown_field(World& world, const FieldId& id) {
    const auto& panels = world.resource<const UiPanels>();
    for (const auto& [panel, layout] : panels.layouts(viewport_of(world))) {
        if (panel != id.first) {
            continue;
        }
        for (const engine_api::UiSlot& slot : layout.fields) {
            if (slot.id != id.second) {
                continue;
            }
            if (auto field = panels.text_field(panel, slot.id)) {
                return ShownField{.id = id, .field = *std::move(field), .rect = slot.rect};
            }
        }
    }
    return std::nullopt;
}

// The one writer of InputGate::typing: after every change of the focus, so it is never a frame behind.
void write_typing_gate(World& world) {
    world.resource<engine_input::InputGate>().typing = world.resource<const UiTextFields>().focused.has_value();
}

void focus_field(World& world, std::optional<FieldId> id) {
    auto& fields = world.resource<UiTextFields>();
    if (fields.focused != id) {
        fields.focused = std::move(id);
        if (fields.focused) {
            world.resource<UiState>().caret = fields.text(fields.focused->first, fields.focused->second).size();
        }
    }
    write_typing_gate(world);
}

void set_text(World& world, const FieldId& id, const UiTextField& field, std::string_view text) {
    auto& fields = world.resource<UiTextFields>();
    std::string& held = fields.texts[id];
    held = engine_api::fit_text_field(field, text);
    if (fields.focused == id) {
        world.resource<UiState>().caret = held.size();
    }
}

// Whether a grid window or a shown button or field is under `point`.
struct Hit {
    bool over_ui = false;
    std::optional<FieldId> field;
};

Hit hit_test(World& world, UiVec2 point) {
    if (world.resource<const UiState>().hidden) {
        return {};
    }
    // Grid windows are drawn above the panels.
    if (const auto* grids = world.try_resource<engine_api::UiGrids>(); grids != nullptr && !grids->empty()) {
        for (const engine_api::GridWindowRect& window : grid_layout(world).windows) {
            if (engine_api::rect_contains(window.rect, point)) {
                return {.over_ui = true, .field = std::nullopt};
            }
        }
    }
    // Then what is drawn last first: centered panels lie over the corner ones (view.cpp).
    const auto& panels = world.resource<const UiPanels>();
    auto layouts = panels.layouts(viewport_of(world));
    const auto centered = [&panels](const auto& entry) {
        const engine_api::UiPanel* panel = panels.panel(entry.first);
        return panel != nullptr && panel->anchor == engine_api::PanelAnchor::Center;
    };
    std::ranges::reverse(layouts);
    std::ranges::stable_partition(layouts, centered);
    for (const auto& [panel, layout] : layouts) {
        for (const engine_api::UiSlot& slot : layout.fields) {
            if (engine_api::rect_contains(slot.rect, point)) {
                return {.over_ui = true, .field = FieldId{panel, slot.id}};
            }
        }
        for (const engine_api::UiSlot& slot : layout.buttons) {
            if (engine_api::rect_contains(slot.rect, point)) {
                return {.over_ui = true, .field = std::nullopt};
            }
        }
    }
    return {};
}

void apply_edit(World& world, const ShownField& shown, const engine_input::KeyEvent* key,
                const engine_input::TextEvent* typed) {
    auto& fields = world.resource<UiTextFields>();
    auto& state = world.resource<UiState>();
    TextEdit edit{.text = fields.text(shown.id.first, shown.id.second), .caret = state.caret};
    if (typed != nullptr) {
        insert_text(edit, typed->text, shown.field.max_chars);
    } else if (key->edit == engine_input::EditKey::Backspace) {
        erase_before(edit);
    } else if (key->edit == engine_input::EditKey::Delete) {
        erase_after(edit);
    } else if (key->edit == engine_input::EditKey::Home) {
        edit.caret = 0;
    } else if (key->edit == engine_input::EditKey::End) {
        edit.caret = edit.text.size();
    } else if (key->key == InputKey::ArrowLeft) {
        caret_left(edit);
    } else if (key->key == InputKey::ArrowRight) {
        caret_right(edit);
    } else {
        return;
    }
    fields.texts[shown.id] = std::move(edit.text);
    state.caret = edit.caret;
}

// The frame's events in order: a press focuses the field under it or releases the focus, then keys and typed text
// go to the focused field.
void text_input_system(World& world) {
    auto& fields = world.resource<UiTextFields>();
    if (fields.focused && !shown_field(world, *fields.focused)) {
        focus_field(world, std::nullopt);
    }
    const auto& input = world.resource<const engine_input::InputState>();
    auto& captured = world.resource<engine_input::UiCapturedKeys>().keys;
    const bool cursor_captured = world.resource<const engine_api::CursorCapture>().captured;
    // Where the pointer was when the frame began: a press is tested where it happened, not where the frame ends.
    std::optional<UiVec2> pointer = world.resource<const UiState>().pointer;
    std::optional<bool> pressed_on_ui;
    for (const engine_input::InputEvent& event : input.events) {
        const auto* key = std::get_if<engine_input::KeyEvent>(&event);
        if (const auto* move = std::get_if<engine_input::PointerMoveEvent>(&event)) {
            pointer = UiVec2{move->x, move->y};
        } else if (key != nullptr && key->down && key->key && engine_api::is_mouse_button(*key->key)) {
            if (!key->repeat && pointer && !cursor_captured) {
                const Hit hit = hit_test(world, *pointer);
                pressed_on_ui = pressed_on_ui.value_or(false) || hit.over_ui;
                if (*key->key == InputKey::MouseLeft) {
                    focus_field(world, hit.field);
                }
            }
        } else if (fields.focused) {
            const auto shown = shown_field(world, *fields.focused);
            if (!shown) {
                continue;
            }
            if (const auto* typed = std::get_if<engine_input::TextEvent>(&event)) {
                apply_edit(world, *shown, nullptr, typed);
            } else if (key != nullptr && key->down) {
                if (key->key) {
                    captured.insert(*key->key);
                }
                if (key->key == InputKey::Enter && !key->repeat) {
                    world.resource<UiState>().submits.push_back(shown->id);
                    focus_field(world, std::nullopt);
                } else {
                    apply_edit(world, *shown, key, nullptr);
                }
            }
        }
    }
    world.resource<engine_input::InputGate>().pointer_over_ui =
        !cursor_captured && pressed_on_ui.value_or(pointer && hit_test(world, *pointer).over_ui);
    write_typing_gate(world);
}

// Runs each submitted field's command: here, because a command cannot run another one.
void run_submits(World& world) {
    const auto submits = std::exchange(world.resource<UiState>().submits, {});
    for (const FieldId& id : submits) {
        const auto shown = shown_field(world, id);
        if (!shown) {
            engine_core::log_info(world, std::format("text field `{}` of panel `{}` is no longer shown; nothing "
                                                     "submitted",
                                                     id.second, id.first));
            continue;
        }
        const std::string text = world.resource<const UiTextFields>().text(id.first, id.second);
        if (shown->field.clear_on_submit) {
            set_text(world, id, shown->field, "");
        }
        // Submitting releases the focus, so the keys are input actions again (Enter sends a chat line, then the
        // player walks on).
        if (world.resource<const UiTextFields>().focused == id) {
            focus_field(world, std::nullopt);
        }
        if (const auto line = engine_api::text_field_submit_line(shown->field, text)) {
            const std::string source = std::format("text field `{}` of panel `{}`", id.second, id.first);
            engine_core::dispatch_command_line(world, source, *line);
        }
    }
}

// The shown field the command's first two words name.
std::expected<ShownField, engine_api::CommandError> named_field(World& world, const CommandArgs& args) {
    const auto panel = args.parse<std::string>(0, "panel");
    if (!panel) {
        return std::unexpected(panel.error());
    }
    const auto field = args.parse<std::string>(1, "field");
    if (!field) {
        return std::unexpected(field.error());
    }
    if (const auto declared = world.resource<const UiPanels>().text_field(*panel, *field); !declared) {
        return std::unexpected(args.failure(declared.error()));
    }
    auto shown = shown_field(world, {*panel, *field});
    if (!shown) {
        return std::unexpected(args.failure(
            std::format("text field `{}` of panel `{}` is not shown (the panel is hidden, or the UI is not built yet)",
                        *field, *panel)));
    }
    return *std::move(shown);
}

// `named_field` for a command of exactly a panel and a field.
std::expected<ShownField, engine_api::CommandError> only_field(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    return named_field(world, args);
}

std::string words_from(const CommandArgs& args, std::size_t from) {
    std::string text;
    for (const std::string& word : args.rest(from)) {
        text += (text.empty() ? "" : " ") + word;
    }
    return text;
}

std::string text_of(World& world, const FieldId& id) {
    return world.resource<const UiTextFields>().text(id.first, id.second);
}

CommandResult focus_command(World& world, const CommandArgs& args) {
    const auto shown = only_field(world, args);
    if (!shown) {
        return std::unexpected(shown.error());
    }
    focus_field(world, shown->id);
    return CommandOutcome::proceed();
}

CommandResult unfocus_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    focus_field(world, std::nullopt);
    return CommandOutcome::proceed();
}

CommandResult type_command(World& world, const CommandArgs& args) {
    const std::string typed = words_from(args, 0);
    if (typed.empty()) {
        return std::unexpected(args.failure("nothing to type; give the text after the command"));
    }
    const auto focused = world.resource<const UiTextFields>().focused;
    const auto shown = focused ? shown_field(world, *focused) : std::nullopt;
    if (!shown) {
        return std::unexpected(
            args.failure("no text field has the keyboard focus; use `ui.focus_field <panel> <field>` first"));
    }
    set_text(world, shown->id, shown->field, text_of(world, shown->id) + typed);
    return CommandOutcome::proceed();
}

CommandResult set_command(World& world, const CommandArgs& args) {
    if (args.rest(0).size() < 2) {
        return std::unexpected(args.failure("expected a panel and a field, then the text (none empties it)"));
    }
    const auto shown = named_field(world, args);
    if (!shown) {
        return std::unexpected(shown.error());
    }
    set_text(world, shown->id, shown->field, words_from(args, 2));
    return CommandOutcome::proceed();
}

CommandResult submit_command(World& world, const CommandArgs& args) {
    const auto shown = only_field(world, args);
    if (!shown) {
        return std::unexpected(shown.error());
    }
    if (!engine_api::text_field_submit_line(shown->field, text_of(world, shown->id))) {
        return std::unexpected(args.failure(std::format(
            "text field `{}` is empty, so there is nothing to submit; type into it first", shown->id.second)));
    }
    world.resource<UiState>().submits.push_back(shown->id);
    return CommandOutcome::proceed();
}

CommandResult assert_field_command(World& world, const CommandArgs& args) {
    if (args.rest(0).size() < 2) {
        return std::unexpected(args.failure("expected a panel and a field, then the text (none: empty)"));
    }
    const auto shown = named_field(world, args);
    if (!shown) {
        return std::unexpected(shown.error());
    }
    const std::string expected = words_from(args, 2);
    const std::string actual = text_of(world, shown->id);
    if (actual != expected) {
        return std::unexpected(
            args.failure(std::format("text field `{}` holds `{}`, expected `{}`", shown->id.second, actual, expected)));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_focused_command(World& world, const CommandArgs& args) {
    const auto shown = only_field(world, args);
    if (!shown) {
        return std::unexpected(shown.error());
    }
    if (world.resource<const UiTextFields>().focused != shown->id) {
        return std::unexpected(
            args.failure(std::format("text field `{}` does not have the keyboard focus", shown->id.second)));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_not_focused_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    if (const auto& focused = world.resource<const UiTextFields>().focused) {
        return std::unexpected(args.failure(
            std::format("text field `{}` of panel `{}` has the keyboard focus", focused->second, focused->first)));
    }
    return CommandOutcome::proceed();
}

}  // namespace

void use_page_text_fields(World& world) {
    if (auto* state = world.try_resource<UiState>()) {
        state->page_fields = true;
    }
}

std::vector<PageTextField> page_text_fields(World& world) {
    std::vector<PageTextField> out;
    if (world.try_resource<UiState>() == nullptr) {
        return out;
    }
    const auto& panels = world.resource<const UiPanels>();
    const auto& fields = world.resource<const UiTextFields>();
    for (const auto& [panel, layout] : panels.layouts(viewport_of(world))) {
        for (const engine_api::UiSlot& slot : layout.fields) {
            if (const auto field = panels.text_field(panel, slot.id)) {
                out.push_back({.key = panel + "/" + slot.id,
                               .rect = slot.rect,
                               .text = fields.text(panel, slot.id),
                               .max_chars = field->max_chars,
                               .focused = fields.focused == FieldId{panel, slot.id}});
            }
        }
    }
    return out;
}

void apply_page_field_event(World& world, PageFieldEvent event, std::string_view key, std::string_view text) {
    const std::size_t slash = key.find('/');
    if (world.try_resource<UiState>() == nullptr || slash == std::string_view::npos) {
        return;
    }
    const auto shown = shown_field(world, {std::string(key.substr(0, slash)), std::string(key.substr(slash + 1))});
    if (!shown) {
        return;
    }
    switch (event) {
        case PageFieldEvent::Text:
            set_text(world, shown->id, shown->field, text);
            break;
        case PageFieldEvent::Submit:
            world.resource<UiState>().submits.push_back(shown->id);
            break;
        case PageFieldEvent::Focus:
            focus_field(world, shown->id);
            break;
        case PageFieldEvent::Blur:
            if (world.resource<const UiTextFields>().focused == shown->id) {
                focus_field(world, std::nullopt);
            }
            break;
    }
}

void install_text_fields(engine_api::App& app) {
    using engine_api::register_command;
    using engine_api::Schedule;
    register_command(app, "ui.focus_field", "ui.focus_field <panel> <field>", &focus_command);
    register_command(app, "ui.unfocus_field", "ui.unfocus_field", &unfocus_command);
    register_command(app, "ui.type_text", "ui.type_text <text...>", &type_command);
    register_command(app, "ui.set_field", "ui.set_field <panel> <field> [text...]", &set_command);
    register_command(app, "ui.submit_field", "ui.submit_field <panel> <field>", &submit_command);
    register_command(app, "assert.ui_field", "assert.ui_field <panel> <field> [text...]", &assert_field_command);
    register_command(app, "assert.ui_focused", "assert.ui_focused <panel> <field>", &assert_focused_command);
    register_command(app, "assert.ui_not_focused", "assert.ui_not_focused", &assert_not_focused_command);
    app.add_system(Schedule::PreUpdate, engine_api::system_desc("ui.text_input", &text_input_system, {}, {},
                                                                {std::string(engine_input::input_ui_gate_set)}));
    app.add_system(Schedule::Update, engine_api::system_desc("ui.run_submits", &run_submits));
}

}  // namespace retreat::engine_ui
