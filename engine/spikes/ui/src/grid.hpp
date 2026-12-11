// Pure item grid rules (spike for task U, lifted by U2): a port of the `Cells` half of
// crates/retreat_engine_api/src/ui_grid.rs (slot windows are not ported). Names follow the Rust ones.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "layout.hpp"

namespace retreat_spike_ui {

constexpr float GRID_CELL = 48.0F;
constexpr float MIN_GRID_CELL = 20.0F;
constexpr float GRID_PADDING = 8.0F;
constexpr float GRID_TITLE_HEIGHT = 26.0F;
constexpr float GRID_WINDOW_GAP = 12.0F;
constexpr float TOOLTIP_WIDTH = 260.0F;
constexpr float TOOLTIP_LINE_HEIGHT = 20.0F;

struct Cell {
    int x = 0;
    int y = 0;
};

struct GridItem {
    std::string id{};
    int x = 0;
    int y = 0;
    int width = 1;  // upright
    int height = 1;
    bool rotated = false;
    std::string label{};
    std::string color = "#8a6d3b";
    std::vector<std::string> tooltip{};

    [[nodiscard]] Cell drawn_size() const {
        return rotated ? Cell{height, width} : Cell{width, height};
    }
};

struct GridView {
    std::string id{};
    std::string title{};
    int columns = 1;
    int rows = 1;
    std::string drop_command{};
    int order = 0;
    std::vector<GridItem> items{};

    [[nodiscard]] const GridItem* item(std::string_view item_id) const;
};

struct GridWindow {
    std::string grid{};
    Rect rect{};
    Rect title{};
    Rect cells{};
};

struct GridLayout {
    float cell = GRID_CELL;
    std::vector<GridWindow> windows{};

    [[nodiscard]] const GridWindow* window(std::string_view grid) const;
};

/// An item being dragged.
struct Drag {
    std::string grid{};
    std::string item{};
    bool rotated = false;
    Cell grab{};  // the grabbed cell, counted from the item's top-left as drawn now
    std::optional<std::pair<std::string, Cell>> target{};  // window and top-left cell
};

/// Windows side by side by `order` then id, tops aligned, centered below `reserved_top`, one shared
/// cell size, the largest whole one at which all fit.
[[nodiscard]] GridLayout compute_grid_layout(const std::vector<GridView>& views, Vec2 viewport, float reserved_top);

[[nodiscard]] Rect item_rect(const GridWindow& window, float cell, const GridItem& item);
[[nodiscard]] std::optional<Cell> cell_at(const GridWindow& window, float cell, Vec2 point);
[[nodiscard]] const GridItem* item_at(const GridView& view, const GridWindow& window, float cell, Vec2 point);

/// The top-left cell for an item of `size` whose grabbed cell `grab` is under `cell`, kept inside.
[[nodiscard]] Cell drop_origin(const GridView& view, Cell cell, Cell grab, Cell size);

/// Whether `size` cells at `at` are inside the grid and free of every item but `moving`.
[[nodiscard]] bool fits_at(const GridView& view, std::string_view moving, Cell size, Cell at);

/// Turns the dragged item (`R` or the right button); the grabbed cell stays inside it.
void rotate_drag(Drag& drag, const GridItem& item);

/// `<drop_command> <item> <x> <y> <0|1>`.
[[nodiscard]] std::string drop_command_line(const GridView& view, std::string_view item, Cell at, bool rotated);

/// Right of the item, or left when there is no room, kept inside the view.
[[nodiscard]] Rect tooltip_rect(Rect item, std::size_t lines, Vec2 viewport);

}  // namespace retreat_spike_ui
