// Item grid windows: cells that hold rectangular items a player drags, rotates and drops, with icons, tooltips and
// scrolling (port of retreat_engine_api/src/ui_grid.rs).
//
// A module puts one UiGridView per window into the UiGrids resource (set_view / remove_view) from an Update system in
// the set `ui.write_grid_views`; a module whose HUD steps aside for open windows reads UiGrids in `ui.read_grid_views`.
// The engine draws them after both and handles the mouse. It decides nothing about items: a drop runs the view's
// command line (`<drop_command> <item> <x> <y> <0|1>`) and the module's next view shows the result.
//
// Shapes: Cells (an item covers `size` cells from (x, y), swapped when rotated) and Slots (named rectangles on a
// canvas of columns x rows cells; an item's x is its slot index and it is drawn fitted into the slot).
//
// Layout is computed from what is shown (compute_grid_layout, pure): windows side by side in `order` then id, centered,
// one shared cell size that shrinks down to min_grid_cell; a window with visible_rows below rows scrolls.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/vec2.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/ui_color.hpp"
#include "retreat_engine_api/ui_panel.hpp"

namespace retreat::engine_api {

using UiCell = retreat::coresdk_math::UVec2;

// The Update sets modules write and read grid views in (in this order).
inline constexpr std::string_view write_grid_views_set = "ui.write_grid_views";
inline constexpr std::string_view read_grid_views_set = "ui.read_grid_views";

// Logical pixels.
inline constexpr float grid_cell = 48.0F;          // side of a cell when there is room
inline constexpr float min_grid_cell = 20.0F;      // the smallest a crowded view shrinks to
inline constexpr float grid_padding = 8.0F;        // between a window's edge and its cells
inline constexpr float grid_title_height = 26.0F;  // a window's title line
inline constexpr float grid_footer_height = 22.0F;
inline constexpr float grid_title_text_size = 18.0F;
inline constexpr float grid_footer_text_size = 15.0F;
// The advance of one character of the default (monospaced) UI font, per pixel of font size.
inline constexpr float ui_font_advance = 0.6F;
inline constexpr float grid_window_gap = 12.0F;
inline constexpr float grid_scrollbar_width = 8.0F;
inline constexpr float tooltip_width = 260.0F;
inline constexpr float tooltip_line_height = 20.0F;

struct UiTooltipLine {
    std::string text{};
    SrgbColor color{};
    [[nodiscard]] bool operator==(const UiTooltipLine&) const = default;
};

struct UiGridItem {
    std::string id{};     // unique among all shown items (the drop command's first argument), one word
    std::uint32_t x = 0;  // top-left cell, or slot index
    std::uint32_t y = 0;
    UiCell size{1, 1};                     // cells, upright
    bool rotated = false;                  // covers size.y x size.x cells
    SrgbColor color{};                     // background of its cells
    std::optional<std::string> image{};    // a PNG in the game's assets, turned with the item
    std::string label{};                   // short text drawn on it
    std::vector<UiTooltipLine> tooltip{};  // shown while hovered (none: no tooltip)

    [[nodiscard]] UiCell drawn_size() const;
    [[nodiscard]] bool operator==(const UiGridItem&) const = default;
};

struct UiGridSlot {
    std::string label{};  // shown in the empty slot
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    UiCell size{1, 1};
    [[nodiscard]] bool operator==(const UiGridSlot&) const = default;
};

struct UiGridView {
    std::string title{};
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    std::uint32_t visible_rows = 0;  // rows shown at once; 0 shows every row
    // nullopt: a cell grid; else the slots of a slot window.
    std::optional<std::vector<UiGridSlot>> slots{};
    std::vector<UiGridItem> items{};
    std::string drop_command{};
    std::int32_t order = 0;  // windows stand left to right by order, then id
    std::string footer{};    // a line under the cells (empty: none)

    [[nodiscard]] bool is_cells() const {
        return !slots.has_value();
    }
    [[nodiscard]] std::uint32_t shown_rows() const;
    [[nodiscard]] bool scrolls() const {
        return shown_rows() < rows;
    }
    [[nodiscard]] std::uint32_t max_scroll() const {
        return rows - shown_rows();
    }
    [[nodiscard]] const UiGridItem* item(std::string_view id) const;
    // What the engine cannot draw (a module bug): an empty window, an item outside it, bad or repeated ids.
    [[nodiscard]] std::expected<void, std::string> validate() const;
    [[nodiscard]] bool operator==(const UiGridView&) const = default;
};

[[nodiscard]] UiCell drawn_size(UiCell size, bool rotated);
[[nodiscard]] std::string drop_command_line(const UiGridView& view, std::string_view item, std::uint32_t x,
                                            std::uint32_t y, bool rotated);
// Whether `item` covering `size` cells fits at (x, y): the drag preview; the module decides the real move.
[[nodiscard]] bool fits_at(const UiGridView& view, std::string_view item, UiCell size, std::uint32_t x,
                           std::uint32_t y);

struct FreeSpot {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    bool rotated = false;
    [[nodiscard]] bool operator==(const FreeSpot&) const = default;
};
// The first free place of a cell window, rows then columns, upright before turned.
[[nodiscard]] std::optional<FreeSpot> first_free_spot(const UiGridView& view, UiCell size);

struct GridWindowRect {
    std::string grid;
    UiRect rect;
    UiRect title;
    UiRect cells;  // the shown cells
    std::optional<UiRect> footer;
    std::optional<UiRect> scrollbar;
};

struct GridLayout {
    float cell = grid_cell;
    std::vector<GridWindowRect> windows;

    [[nodiscard]] const GridWindowRect* window(std::string_view grid) const;
};

struct GridViewRef {
    std::string_view id;
    const UiGridView* view = nullptr;  // not owned: points into the caller's views
};

// The width of one line of `text` at `size` in the UI font (code points, monospaced).
[[nodiscard]] float ui_text_width(std::string_view text, float size);
// Places the windows between `reserved_top` and `reserved_bottom` pixels taken at the top and bottom.
[[nodiscard]] GridLayout compute_grid_layout(const std::vector<GridViewRef>& views, UiVec2 viewport, float reserved_top,
                                             float reserved_bottom = 0.0F);
// The rectangle of `size` cells at (x, y) of a window scrolled to `scroll`, on screen (may reach outside it).
[[nodiscard]] UiRect cells_rect(const GridWindowRect& window, float cell, std::uint32_t scroll, std::uint32_t x,
                                std::uint32_t y, UiCell size);
// Where an item is drawn: its cells, or centered in its slot at its own proportions.
[[nodiscard]] UiRect item_rect(const UiGridView& view, const GridWindowRect& window, float cell, std::uint32_t scroll,
                               const UiGridItem& item);
[[nodiscard]] bool rect_contains(const UiRect& rect, UiVec2 point);
// The cell (counting scrolled rows) under `point`, over the shown cells only.
[[nodiscard]] std::optional<UiCell> cell_at(const GridWindowRect& window, float cell, std::uint32_t scroll,
                                            UiVec2 point);
[[nodiscard]] std::optional<std::uint32_t> slot_at(const UiGridView& view, UiCell cell);
[[nodiscard]] const UiGridItem* item_at(const UiGridView& view, const GridWindowRect& window, float cell,
                                        std::uint32_t scroll, UiVec2 point);
// Where a dragged item lands with the pointer over `cell`: the grabbed cell stays under it, inside the grid when it
// can; for slots, (slot, 0). nullopt over a slot window's empty canvas.
[[nodiscard]] std::optional<UiCell> drop_origin(const UiGridView& view, UiCell cell, UiCell grab, UiCell size);
// Right of the item, or left of it without room, kept inside the view.
[[nodiscard]] UiRect tooltip_rect(const UiRect& item, std::size_t lines, UiVec2 viewport);

struct UiGridDrag {
    std::string grid;  // the window it was taken from
    std::string item;
    UiCell size{1, 1};  // upright
    bool rotated = false;
    UiCell grab{0, 0};                                     // the grabbed cell, from the item's top-left as drawn now
    std::optional<std::pair<std::string, UiCell>> target;  // where it would land

    [[nodiscard]] UiCell drawn_size() const;
    void rotate();  // 90 degrees clockwise; the grabbed cell turns with it
    [[nodiscard]] bool operator==(const UiGridDrag&) const = default;
};

// Every shown grid window and what the pointer does with them (a resource). Modules write views; the engine writes
// scroll, drag and hover. The errors are messages that name what is shown.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map allocates when moved
class UiGrids {
public:
    // FatalError on a grid id that is not one word or an invalid view: a module bug.
    void set_view(std::string_view grid, UiGridView view);
    void remove_view(std::string_view grid);

    [[nodiscard]] const UiGridView* view(std::string_view grid) const;
    [[nodiscard]] std::vector<GridViewRef> views() const;  // by id
    [[nodiscard]] bool empty() const {
        return views_.empty();
    }
    [[nodiscard]] std::uint32_t scroll(std::string_view grid) const;
    [[nodiscard]] std::expected<void, std::string> set_scroll(std::string_view grid, std::uint32_t row);

    [[nodiscard]] const std::optional<UiGridDrag>& drag() const {
        return drag_;
    }
    [[nodiscard]] UiGridDrag* drag_mut() {
        return drag_ ? &*drag_ : nullptr;
    }
    [[nodiscard]] std::expected<void, std::string> start_drag(std::string_view grid, std::string_view item,
                                                              UiCell grab);
    std::optional<UiGridDrag> cancel_drag() {
        return std::exchange(drag_, std::nullopt);
    }
    // (grid, item) under the pointer.
    [[nodiscard]] const std::optional<std::pair<std::string, std::string>>& hovered() const {
        return hovered_;
    }
    void set_hovered(std::optional<std::pair<std::string, std::string>> hovered) {
        hovered_ = std::move(hovered);
    }
    // Shift-click: the drop line that moves `item` to the first free place of another cell window.
    [[nodiscard]] std::expected<std::string, std::string> quick_move_line(std::string_view grid,
                                                                          std::string_view item) const;
    // The error for a window that is not shown, naming those that are.
    [[nodiscard]] std::string unknown(std::string_view grid) const;

private:
    void forget_missing();

    std::map<std::string, UiGridView, std::less<>> views_;
    std::map<std::string, std::uint32_t, std::less<>> scroll_;
    std::optional<UiGridDrag> drag_;
    std::optional<std::pair<std::string, std::string>> hovered_;
};

// Declares the two grid view sets in Update and the UiGrids resource (once per app).
void add_ui_grid_contract(App& app);

}  // namespace retreat::engine_api
