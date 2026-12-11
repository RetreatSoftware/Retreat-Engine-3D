// Pure UI layout (spike for task U, lifted by U1/U2): panels and their corner stacking, a port of
// `compute_panel_layout` and `UiPanels::layouts` (crates/retreat_engine_api/src/ui_panel.rs), and the
// `{key:<action>}` label filling. RmlUi draws what these say; it never lays a panel out itself.
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace retreat_spike_ui {

constexpr float PANEL_MARGIN = 12.0F;
constexpr float PANEL_GAP = 8.0F;
constexpr float BUTTON_HEIGHT = 36.0F;
constexpr float MIN_BUTTON_HEIGHT = 12.0F;
constexpr float ROW_MAX_BUTTON_WIDTH = 150.0F;
constexpr float COLUMN_BUTTON_WIDTH = 220.0F;
constexpr float TITLE_HEIGHT = 28.0F;

struct Vec2 {
    float x = 0.0F;
    float y = 0.0F;
};

struct Rect {
    float left = 0.0F;
    float top = 0.0F;
    float width = 0.0F;
    float height = 0.0F;

    [[nodiscard]] bool contains(Vec2 point) const {
        return point.x >= left && point.x < left + width && point.y >= top && point.y < top + height;
    }
};

enum class PanelAnchor { TopLeft, TopRight, BottomLeft, Center };
enum class PanelDirection { Row, Column };

struct ButtonEntry {
    std::string id{};
    std::string label{};  // may hold `{key:<action>}`
    std::string command_line{};
    bool hidden = false;
};

struct TextField {
    std::string id{};
    std::string placeholder{};
    int max_chars = 32;
    std::string submit_command{};
    bool clear_on_submit = false;
    std::string empty_submit_line{};  // empty: an empty field submits nothing
};

struct Panel {
    std::string id{};
    std::string title{};  // empty: no title
    PanelAnchor anchor = PanelAnchor::TopLeft;
    PanelDirection direction = PanelDirection::Column;
    std::vector<TextField> fields{};
    std::vector<ButtonEntry> entries{};
    bool visible = true;
};

struct SlotRect {
    std::string id{};
    Rect rect{};
};

struct PanelLayout {
    std::string panel{};
    Rect bounds{};
    Rect title{};  // zero height: no title
    std::vector<SlotRect> fields{};
    std::vector<SlotRect> buttons{};

    [[nodiscard]] bool empty() const {
        return fields.empty() && buttons.empty();
    }
};

/// Hidden entries take no slot. An empty panel lays out to nothing.
[[nodiscard]] PanelLayout compute_panel_layout(const Panel& panel, Vec2 viewport);

/// Every visible, non-empty panel, in id order; panels at one corner stack (top corners downward,
/// bottom left upward) `PANEL_GAP` apart; centered panels do not stack.
[[nodiscard]] std::vector<PanelLayout> stack_panels(const std::vector<Panel>& panels, Vec2 viewport);

/// The action ids named by `{key:<action>}` placeholders in `text`.
[[nodiscard]] std::vector<std::string> key_label_actions(std::string_view text);

/// `text` with every placeholder replaced by `key_name(action)`.
[[nodiscard]] std::string fill_key_labels(std::string_view text,
                                          const std::function<std::string(const std::string&)>& key_name);

}  // namespace retreat_spike_ui
