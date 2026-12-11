// What the UI shows, as plain data, and the pure rules that turn it into positioned elements (spike for
// task U). RmlUi never decides a position: `build_elements` does, and the app keeps one RmlUi element per
// id, so hover, a pending click and a text field's caret survive every change.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "grid.hpp"
#include "layout.hpp"

namespace retreat_spike_ui {

struct HudBar {
    std::string id{};  // also its fill's style class (health, stamina, mana)
    float fraction = 1.0F;
    std::string text{};
};

struct Hud {
    std::vector<std::string> lines{};  // top center
    std::vector<HudBar> bars{};        // bottom center
};

struct Hover {
    std::string grid{};
    std::string item{};
};

struct UiModel {
    std::vector<Panel> panels{};
    std::vector<GridView> grids{};
    Hud hud{};
    std::map<std::string, std::string> key_names{};    // action -> key shown
    std::map<std::string, std::string> field_texts{};  // "<panel>/<field>" -> text, mirrored from RmlUi
    std::optional<Drag> drag{};
    std::optional<Hover> hover{};
    Vec2 pointer{};
    Vec2 viewport{1280.0F, 720.0F};
};

/// One element the app keeps in RmlUi, identified by `id`.
struct UiElement {
    std::string layer{};  // "panels", "hud", "grids", "overlay": later layers draw above earlier ones
    std::string id{};
    std::string tag{};  // div, button or input
    std::string classes{};
    Rect rect{};
    std::string text{};
    std::string style{};    // extra declarations after left, top, width, height
    std::string command{};  // buttons: the line a click runs
    std::string panel{};    // input: its panel and field
    std::string field{};
    int max_chars = 0;
};

struct UiScene {
    std::vector<UiElement> elements{};
    std::vector<PanelLayout> panels{};
    GridLayout grids{};
};

/// The panels stacked and filled in, the grids below the top panels, the HUD and the overlay (tooltip,
/// drop preview, dragged item).
[[nodiscard]] UiScene build_scene(const UiModel& model);

/// The lowest edge of the panels at the top corners (item windows stay below it).
[[nodiscard]] float top_area_bottom(const std::vector<Panel>& panels, const std::vector<PanelLayout>& layouts);

// Pointer and drag rules. `point` is in view pixels.
void drag_press(UiModel& model, Vec2 point);
void drag_move(UiModel& model, Vec2 point);
void drag_rotate(UiModel& model);
/// The drop command to run, if the item landed somewhere new where it fits; the drag ends.
[[nodiscard]] std::optional<std::string> drag_release(UiModel& model);
void drag_cancel(UiModel& model);
/// The center of `item`'s cell `cell` (counted from its top-left), for scripts and checks.
[[nodiscard]] std::optional<Vec2> item_point(const UiModel& model, const std::string& grid, const std::string& item,
                                             Cell cell);

}  // namespace retreat_spike_ui
