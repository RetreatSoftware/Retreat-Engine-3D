// The UI toolkit for modules: panels of buttons (and text fields) that run command lines, and the pure rules that lay
// them out (port of retreat_engine_api/src/ui_panel.rs).
//
// A module declares a panel with register_panel: an id, an optional title, where it sits (PanelAnchor), which way its
// buttons run (PanelDirection) and the buttons (id, label, command line). The engine draws it and a click (or
// `ui.press <panel> <entry>`) runs the entry's command line through the command registry. A module shows and hides its
// panel with UiPanels::set_visible or `ui.show_panel` / `ui.hide_panel`.
//
// Layout is computed from what is shown (compute_panel_layout): hiding a button re-flows its siblings and a narrow view
// shrinks them. Text fields are data and layout only so far; drawing and typing arrive with task U2.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/vec2.hpp"
#include "retreat_engine_api/app.hpp"

namespace retreat::engine_api {

using UiVec2 = retreat::coresdk_math::Vec2;

// Logical pixels.
inline constexpr float panel_margin = 12.0F;           // between the view's edge and a panel
inline constexpr float panel_gap = 8.0F;               // between two buttons
inline constexpr float button_height = 36.0F;          // shrinks in a column that does not fit
inline constexpr float min_button_height = 12.0F;      // smallest height of a squeezed column
inline constexpr float row_max_button_width = 150.0F;  // row buttons shrink when the view is narrow
inline constexpr float column_button_width = 220.0F;   // or as wide as the view allows
inline constexpr float title_height = 28.0F;           // the title line of a titled panel
// Panels whose id ends with this are debug panels: drawn only while UiPanels::debug_shown (F1, `ui.toggle_debug`).
inline constexpr std::string_view debug_panel_suffix = "_test";

enum class PanelAnchor : std::uint8_t { TopLeft, TopRight, BottomLeft, Center };
enum class PanelDirection : std::uint8_t { Row, Column };

struct UiButtonEntry {
    std::string id;            // unique within its panel, one word
    std::string label;         // may contain {key:<action>}
    std::string command_line;  // run by a click or `ui.press`
    [[nodiscard]] bool operator==(const UiButtonEntry&) const = default;
};

// A text field's text and the space between its edge and the text, in logical pixels.
inline constexpr float field_text_size = 16.0F;
inline constexpr float field_padding = 8.0F;

struct UiTextField {
    std::string id;
    std::string placeholder;
    std::size_t max_chars = 0;
    std::string submit_command;  // submitting runs `<submit_command> <text>`
    bool clear_on_submit = false;
    // Run when an empty (or blank) field is submitted; nullopt: nothing runs.
    std::optional<std::string> empty_submit_line;
};

struct UiPanel {
    std::string id;  // unique, one word
    std::optional<std::string> title;
    PanelAnchor anchor = PanelAnchor::TopLeft;
    PanelDirection direction = PanelDirection::Row;
    std::vector<UiButtonEntry> entries;  // in display order
    bool visible = false;                // shown from the start
};

// A rectangle in logical pixels from the view's top left corner.
struct UiRect {
    float left = 0.0F;
    float top = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
    [[nodiscard]] bool operator==(const UiRect&) const = default;
};

// Where one button or text field goes.
struct UiSlot {
    std::string id;
    UiRect rect;
};

struct PanelLayout {
    UiRect bounds;  // title, fields and buttons
    std::optional<UiRect> title;
    std::vector<UiSlot> fields;
    std::vector<UiSlot> buttons;

    [[nodiscard]] bool is_empty() const {
        return fields.empty() && buttons.empty();
    }
    void shift_down(float by);
};

// Pure. Every field and button takes one slot, fields first. A row shares the width equally (at most
// row_max_button_width each); a column's slots shrink in height when it would not fit the view.
[[nodiscard]] PanelLayout compute_panel_layout(const std::vector<UiTextField>& fields,
                                               const std::vector<UiButtonEntry>& entries, bool has_title,
                                               PanelAnchor anchor, PanelDirection direction, UiVec2 viewport);

// Every panel of the app (a resource). The mutators' errors are messages that name the valid ids.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
class UiPanels {
public:
    // FatalError on an id that is empty, has whitespace or is registered twice, or bad or repeated entry ids.
    void add(UiPanel panel);
    // Gives a registered panel its text fields, in one call. FatalError on a mistake.
    void add_text_fields(std::string_view panel, std::vector<UiTextField> fields);

    // Every shown panel in id order; panels at one top corner stack downward and at the bottom left upward.
    [[nodiscard]] std::vector<std::pair<std::string, PanelLayout>> layouts(UiVec2 viewport) const;

    [[nodiscard]] bool debug_shown() const {
        return debug_shown_;
    }
    void set_debug_shown(bool shown) {
        debug_shown_ = shown;
    }
    // Visible, not covered, and a debug panel only while debug is shown.
    [[nodiscard]] bool is_drawn(std::string_view id) const;
    // While another window is on top the panel is not drawn, but stays visible to its owner.
    [[nodiscard]] std::expected<void, std::string> set_covered(std::string_view id, bool covered);
    // Adds a button to a panel another plugin registered, before the entry `before` (nullopt: at the end).
    [[nodiscard]] std::expected<void, std::string> insert_entry(std::string_view id,
                                                                std::optional<std::string_view> before,
                                                                UiButtonEntry entry);
    // Every title and button label (the engine checks their {key:..} names).
    [[nodiscard]] std::vector<std::string> labels() const;
    [[nodiscard]] std::vector<std::string> ids() const;
    [[nodiscard]] const UiPanel* panel(std::string_view id) const;
    [[nodiscard]] bool is_visible(std::string_view id) const;
    [[nodiscard]] std::expected<void, std::string> set_visible(std::string_view id, bool visible);
    [[nodiscard]] std::vector<UiButtonEntry> visible_entries(std::string_view id) const;
    [[nodiscard]] std::vector<UiTextField> text_fields(std::string_view id) const;
    [[nodiscard]] std::expected<UiTextField, std::string> text_field(std::string_view panel,
                                                                     std::string_view field) const;
    [[nodiscard]] std::expected<void, std::string> hide_entry(std::string_view id, std::string_view entry);
    [[nodiscard]] std::expected<void, std::string> show_entry(std::string_view id, std::string_view entry);
    [[nodiscard]] std::expected<UiButtonEntry, std::string> entry(std::string_view id, std::string_view entry) const;
    // (`panel/entry`, command id) of every entry whose command `is_registered` rejects.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> entries_with_unknown_commands(
        const std::function<bool(std::string_view)>& is_registered) const;

private:
    // NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
    struct State {
        UiPanel panel;
        bool visible = false;
        bool covered = false;
        std::set<std::string, std::less<>> hidden_entries;
        std::vector<UiTextField> text_fields;
    };
    [[nodiscard]] std::expected<const State*, std::string> state(std::string_view id) const;
    [[nodiscard]] std::expected<State*, std::string> state_mut(std::string_view id);

    std::map<std::string, State, std::less<>> panels_;
    bool debug_shown_ = false;
};

// What every text field holds and which has the keyboard focus (a resource the engine mirrors from the widgets;
// modules read it). Keys are (panel, field).
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
struct UiTextFields {
    std::map<std::pair<std::string, std::string>, std::string> texts;
    std::optional<std::pair<std::string, std::string>> focused;

    [[nodiscard]] std::string text(std::string_view panel, std::string_view field) const;
    [[nodiscard]] bool is_typing() const {
        return focused.has_value();
    }
};

// `<submit_command> <text>`; for a blank text the field's empty_submit_line (nullopt: nothing runs).
[[nodiscard]] std::optional<std::string> text_field_submit_line(const UiTextField& field, std::string_view text);
// `text` cut to max_chars characters (UTF-8 code points) and to one line.
[[nodiscard]] std::string fit_text_field(const UiTextField& field, std::string_view text);

void register_panel(App& app, UiPanel panel);
void register_text_fields(App& app, std::string_view panel, std::vector<UiTextField> fields);

}  // namespace retreat::engine_api
