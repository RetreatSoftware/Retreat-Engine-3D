#include "retreat_engine_api/ui_grid.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "retreat_engine_api/error.hpp"

namespace retreat::engine_api {

namespace {

[[nodiscard]] bool has_blank(std::string_view text) {
    return std::ranges::any_of(text, [](char character) {
        return character == ' ' || character == '\t' || character == '\n' || character == '\r' || character == '\v' ||
               character == '\f';
    });
}

[[nodiscard]] std::uint32_t saturating_sub(std::uint32_t a, std::uint32_t b) {
    return a > b ? a - b : 0;
}

[[nodiscard]] std::string no_item(std::string_view grid, std::string_view item) {
    return "window `" + std::string(grid) + "` shows no item `" + std::string(item) + "`";
}

// A window is as wide as its cells (and scroll bar), and never narrower than its title or footer line.
[[nodiscard]] float window_width(const UiGridView& view, float cell) {
    const float bar = view.scrolls() ? grid_scrollbar_width + grid_padding / 2.0F : 0.0F;
    const float content =
        std::max({static_cast<float>(view.columns) * cell + bar, ui_text_width(view.title, grid_title_text_size),
                  ui_text_width(view.footer, grid_footer_text_size)});
    return content + 2.0F * grid_padding;
}

[[nodiscard]] float window_height(const UiGridView& view, float cell) {
    const float footer = view.footer.empty() ? 0.0F : grid_footer_height;
    return grid_title_height + static_cast<float>(view.shown_rows()) * cell + 2.0F * grid_padding + footer;
}

[[nodiscard]] float total_width(const std::vector<GridViewRef>& views, float cell) {
    float width = 0.0F;
    for (const GridViewRef& ref : views) {
        width += window_width(*ref.view, cell);
    }
    return width;
}

[[nodiscard]] float tallest_window(const std::vector<GridViewRef>& views, float cell) {
    float height = 0.0F;
    for (const GridViewRef& ref : views) {
        height = std::max(height, window_height(*ref.view, cell));
    }
    return height;
}

[[nodiscard]] GridWindowRect window_rect(const GridViewRef& ref, float cell, float left, float top) {
    const UiGridView& view = *ref.view;
    const float width = window_width(view, cell);
    GridWindowRect window{
        .grid = std::string(ref.id),
        .rect = {.left = left, .top = top, .width = width, .height = window_height(view, cell)},
        .title = {.left = left + grid_padding,
                  .top = top,
                  .width = width - 2.0F * grid_padding,
                  .height = grid_title_height},
        .cells = {.left = left + grid_padding,
                  .top = top + grid_title_height + grid_padding,
                  .width = static_cast<float>(view.columns) * cell,
                  .height = static_cast<float>(view.shown_rows()) * cell},
        .footer = std::nullopt,
        .scrollbar = std::nullopt,
    };
    if (!view.footer.empty()) {
        window.footer = UiRect{.left = left + grid_padding,
                               .top = window.cells.top + window.cells.height + grid_padding / 2.0F,
                               .width = width - 2.0F * grid_padding,
                               .height = grid_footer_height};
    }
    if (view.scrolls()) {
        window.scrollbar = UiRect{.left = window.cells.left + window.cells.width + grid_padding / 2.0F,
                                  .top = window.cells.top,
                                  .width = grid_scrollbar_width,
                                  .height = window.cells.height};
    }
    return window;
}

struct GridContractDeclared {};

}  // namespace

UiCell drawn_size(UiCell size, bool rotated) {
    return rotated ? UiCell{size.y, size.x} : size;
}

UiCell UiGridItem::drawn_size() const {
    return engine_api::drawn_size(size, rotated);
}

UiCell UiGridDrag::drawn_size() const {
    return engine_api::drawn_size(size, rotated);
}

void UiGridDrag::rotate() {
    const UiCell drawn = drawn_size();
    // Clockwise: the cell at (x, y) of a w x h item goes to (h - 1 - y, x).
    grab = UiCell{saturating_sub(saturating_sub(drawn.y, 1), grab.y), grab.x};
    rotated = !rotated;
}

std::uint32_t UiGridView::shown_rows() const {
    return visible_rows == 0 || visible_rows >= rows ? rows : visible_rows;
}

const UiGridItem* UiGridView::item(std::string_view id) const {
    const auto found = std::ranges::find(items, id, &UiGridItem::id);
    return found == items.end() ? nullptr : &*found;
}

std::expected<void, std::string> UiGridView::validate() const {
    if (columns == 0 || rows == 0) {
        return std::unexpected("a grid window needs at least one column and one row");
    }
    if (std::ranges::all_of(drop_command, [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; })) {
        return std::unexpected("a grid window needs a drop command");
    }
    std::set<std::string_view> seen;
    for (const UiGridItem& entry : items) {
        const std::string name = "item `" + entry.id + "`";
        if (entry.id.empty() || has_blank(entry.id)) {
            return std::unexpected("item id `" + entry.id + "` must be one word");
        }
        if (!seen.insert(entry.id).second) {
            return std::unexpected(name + " is listed twice");
        }
        if (entry.size.x == 0 || entry.size.y == 0) {
            return std::unexpected(name + " has an empty size");
        }
        if (slots) {
            if (entry.x >= slots->size()) {
                return std::unexpected(name + " is in slot " + std::to_string(entry.x) + ", but the window has " +
                                       std::to_string(slots->size()) + " slots");
            }
            continue;
        }
        const UiCell size = entry.drawn_size();
        if (std::uint64_t{entry.x} + size.x > columns || std::uint64_t{entry.y} + size.y > rows) {
            return std::unexpected(name + " at (" + std::to_string(entry.x) + ", " + std::to_string(entry.y) +
                                   ") covering " + std::to_string(size.x) + "x" + std::to_string(size.y) +
                                   " leaves the " + std::to_string(columns) + "x" + std::to_string(rows) + " grid");
        }
    }
    if (slots) {
        for (const UiGridSlot& slot : *slots) {
            if (std::uint64_t{slot.x} + slot.size.x > columns || std::uint64_t{slot.y} + slot.size.y > rows) {
                return std::unexpected("slot `" + slot.label + "` leaves the window");
            }
        }
    }
    return {};
}

std::string drop_command_line(const UiGridView& view, std::string_view item, std::uint32_t x, std::uint32_t y,
                              bool rotated) {
    return view.drop_command + " " + std::string(item) + " " + std::to_string(x) + " " + std::to_string(y) + " " +
           (rotated ? "1" : "0");
}

bool fits_at(const UiGridView& view, std::string_view item, UiCell size, std::uint32_t x, std::uint32_t y) {
    if (view.slots) {
        return x < view.slots->size() &&
               std::ranges::all_of(
                   view.items, [&](const UiGridItem& other) { return other.id == item || other.x != x; });
    }
    if (std::uint64_t{x} + size.x > view.columns || std::uint64_t{y} + size.y > view.rows) {
        return false;
    }
    return std::ranges::all_of(view.items, [&](const UiGridItem& other) {
        const UiCell taken = other.drawn_size();
        return other.id == item || x + size.x <= other.x || other.x + taken.x <= x || y + size.y <= other.y ||
               other.y + taken.y <= y;
    });
}

std::optional<FreeSpot> first_free_spot(const UiGridView& view, UiCell size) {
    if (!view.is_cells()) {
        return std::nullopt;
    }
    const int turns = size.x == size.y ? 1 : 2;
    for (int turn = 0; turn < turns; ++turn) {
        const bool rotated = turn == 1;
        const UiCell drawn = drawn_size(size, rotated);
        for (std::uint32_t y = 0; y < view.rows; ++y) {
            for (std::uint32_t x = 0; x < view.columns; ++x) {
                // An empty id matches no item, so every item blocks.
                if (fits_at(view, "", drawn, x, y)) {
                    return FreeSpot{.x = x, .y = y, .rotated = rotated};
                }
            }
        }
    }
    return std::nullopt;
}

const GridWindowRect* GridLayout::window(std::string_view grid) const {
    const auto found = std::ranges::find(windows, grid, &GridWindowRect::grid);
    return found == windows.end() ? nullptr : &*found;
}

float ui_text_width(std::string_view text, float size) {
    // Code points: every byte that is not a UTF-8 continuation byte.
    const auto count =
        std::ranges::count_if(text, [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; });
    return static_cast<float>(count) * size * ui_font_advance;
}

GridLayout compute_grid_layout(const std::vector<GridViewRef>& views, UiVec2 viewport, float reserved_top,
                               float reserved_bottom) {
    const float room_top = std::clamp(reserved_top, 0.0F, viewport.y);
    const float room_height = std::max(viewport.y - room_top - std::max(reserved_bottom, 0.0F), 0.0F);
    std::vector<GridViewRef> ordered = views;
    std::ranges::sort(ordered, [](const GridViewRef& a, const GridViewRef& b) {
        return a.view->order != b.view->order ? a.view->order < b.view->order : a.id < b.id;
    });
    GridLayout layout;
    if (ordered.empty()) {
        return layout;
    }
    // The largest whole cell size at which every window fits side by side (width is not linear in the cell size).
    const float gaps = grid_window_gap * (static_cast<float>(ordered.size()) + 1.0F);
    layout.cell = min_grid_cell;
    for (auto candidate = static_cast<int>(grid_cell); candidate >= static_cast<int>(min_grid_cell); --candidate) {
        const auto cell = static_cast<float>(candidate);
        if (total_width(ordered, cell) + gaps <= viewport.x &&
            tallest_window(ordered, cell) + 2.0F * grid_window_gap <= room_height) {
            layout.cell = cell;
            break;
        }
    }
    const float used =
        total_width(ordered, layout.cell) + grid_window_gap * (static_cast<float>(ordered.size()) - 1.0F);
    float left = std::floor(std::max((viewport.x - used) / 2.0F, grid_window_gap));
    // Tops line up: the tallest window is centered vertically in the room between the reserved areas.
    const float top =
        std::floor(room_top + std::max((room_height - tallest_window(ordered, layout.cell)) / 2.0F, grid_window_gap));
    for (const GridViewRef& ref : ordered) {
        layout.windows.push_back(window_rect(ref, layout.cell, left, top));
        left += layout.windows.back().rect.width + grid_window_gap;
    }
    return layout;
}

UiRect cells_rect(const GridWindowRect& window, float cell, std::uint32_t scroll, std::uint32_t x, std::uint32_t y,
                  UiCell size) {
    return {.left = window.cells.left + static_cast<float>(x) * cell,
            .top = window.cells.top + (static_cast<float>(y) - static_cast<float>(scroll)) * cell,
            .width = static_cast<float>(size.x) * cell,
            .height = static_cast<float>(size.y) * cell};
}

UiRect item_rect(const UiGridView& view, const GridWindowRect& window, float cell, std::uint32_t scroll,
                 const UiGridItem& item) {
    if (!view.slots) {
        return cells_rect(window, cell, scroll, item.x, item.y, item.drawn_size());
    }
    const UiGridSlot& slot = view.slots->at(item.x);
    const UiRect room = cells_rect(window, cell, scroll, slot.x, slot.y, slot.size);
    const float wide = static_cast<float>(item.drawn_size().x) * cell;
    const float tall = static_cast<float>(item.drawn_size().y) * cell;
    const float scale = std::min({room.width / wide, room.height / tall, 1.0F});
    const float width = wide * scale;
    const float height = tall * scale;
    return {.left = room.left + (room.width - width) / 2.0F,
            .top = room.top + (room.height - height) / 2.0F,
            .width = width,
            .height = height};
}

bool rect_contains(const UiRect& rect, UiVec2 point) {
    return point.x >= rect.left && point.x < rect.left + rect.width && point.y >= rect.top &&
           point.y < rect.top + rect.height;
}

std::optional<UiCell> cell_at(const GridWindowRect& window, float cell, std::uint32_t scroll, UiVec2 point) {
    if (!rect_contains(window.cells, point)) {
        return std::nullopt;
    }
    const auto x = static_cast<std::uint32_t>(std::floor((point.x - window.cells.left) / cell));
    const auto y = static_cast<std::uint32_t>(std::floor((point.y - window.cells.top) / cell));
    return UiCell{x, y + scroll};
}

std::optional<std::uint32_t> slot_at(const UiGridView& view, UiCell cell) {
    if (!view.slots) {
        return std::nullopt;
    }
    std::uint32_t index = 0;
    for (const UiGridSlot& slot : *view.slots) {
        if (cell.x >= slot.x && cell.x < slot.x + slot.size.x && cell.y >= slot.y && cell.y < slot.y + slot.size.y) {
            return index;
        }
        ++index;
    }
    return std::nullopt;
}

const UiGridItem* item_at(const UiGridView& view, const GridWindowRect& window, float cell, std::uint32_t scroll,
                          UiVec2 point) {
    if (!rect_contains(window.cells, point)) {
        return nullptr;
    }
    const auto found = std::ranges::find_if(view.items, [&](const UiGridItem& item) {
        return rect_contains(item_rect(view, window, cell, scroll, item), point);
    });
    return found == view.items.end() ? nullptr : &*found;
}

std::optional<UiCell> drop_origin(const UiGridView& view, UiCell cell, UiCell grab, UiCell size) {
    if (view.slots) {
        const std::optional<std::uint32_t> slot = slot_at(view, cell);
        return slot ? std::optional<UiCell>(UiCell{*slot, 0}) : std::nullopt;
    }
    const std::uint32_t grab_x = std::min(grab.x, saturating_sub(size.x, 1));
    const std::uint32_t grab_y = std::min(grab.y, saturating_sub(size.y, 1));
    return UiCell{std::min(saturating_sub(cell.x, grab_x), saturating_sub(view.columns, size.x)),
                  std::min(saturating_sub(cell.y, grab_y), saturating_sub(view.rows, size.y))};
}

UiRect tooltip_rect(const UiRect& item, std::size_t lines, UiVec2 viewport) {
    const float height = static_cast<float>(lines) * tooltip_line_height + 2.0F * grid_padding;
    float left = item.left + item.width + grid_padding;
    if (left + tooltip_width > viewport.x) {
        left = item.left - grid_padding - tooltip_width;
    }
    left = std::clamp(left, 0.0F, std::max(viewport.x - tooltip_width, 0.0F));
    const float top = std::clamp(item.top, 0.0F, std::max(viewport.y - height, 0.0F));
    return {.left = left, .top = top, .width = tooltip_width, .height = height};
}

void UiGrids::set_view(std::string_view grid, UiGridView view) {
    if (grid.empty() || has_blank(grid)) {
        throw FatalError("UiGrids::set_view: grid id `" + std::string(grid) + "` must be one word");
    }
    if (const auto problem = view.validate(); !problem) {
        throw FatalError("UiGrids::set_view: window `" + std::string(grid) + "`: " + problem.error());
    }
    if (const auto found = scroll_.find(grid); found != scroll_.end()) {
        found->second = std::min(found->second, view.max_scroll());
    }
    views_.insert_or_assign(std::string(grid), std::move(view));
    forget_missing();
}

void UiGrids::remove_view(std::string_view grid) {
    if (const auto found = views_.find(grid); found != views_.end()) {
        views_.erase(found);
    }
    if (const auto found = scroll_.find(grid); found != scroll_.end()) {
        scroll_.erase(found);
    }
    forget_missing();
}

void UiGrids::forget_missing() {
    const auto shown = [this](std::string_view grid, std::string_view item) {
        const UiGridView* window = view(grid);
        return window != nullptr && window->item(item) != nullptr;
    };
    if (drag_ && !shown(drag_->grid, drag_->item)) {
        drag_.reset();
    }
    if (hovered_ && !shown(hovered_->first, hovered_->second)) {
        hovered_.reset();
    }
}

const UiGridView* UiGrids::view(std::string_view grid) const {
    const auto found = views_.find(grid);
    return found == views_.end() ? nullptr : &found->second;
}

std::vector<GridViewRef> UiGrids::views() const {
    std::vector<GridViewRef> out;
    out.reserve(views_.size());
    for (const auto& [id, window] : views_) {
        out.push_back({.id = id, .view = &window});
    }
    return out;
}

std::uint32_t UiGrids::scroll(std::string_view grid) const {
    const auto found = scroll_.find(grid);
    return found == scroll_.end() ? 0 : found->second;
}

std::expected<void, std::string> UiGrids::set_scroll(std::string_view grid, std::uint32_t row) {
    const UiGridView* window = view(grid);
    if (window == nullptr) {
        return std::unexpected(unknown(grid));
    }
    scroll_.insert_or_assign(std::string(grid), std::min(row, window->max_scroll()));
    return {};
}

std::expected<void, std::string> UiGrids::start_drag(std::string_view grid, std::string_view item, UiCell grab) {
    const UiGridView* window = view(grid);
    if (window == nullptr) {
        return std::unexpected(unknown(grid));
    }
    const UiGridItem* found = window->item(item);
    if (found == nullptr) {
        return std::unexpected(no_item(grid, item));
    }
    const UiCell drawn = found->drawn_size();
    drag_ = UiGridDrag{
        .grid = std::string(grid),
        .item = std::string(item),
        .size = found->size,
        .rotated = found->rotated,
        .grab = {std::min(grab.x, saturating_sub(drawn.x, 1)), std::min(grab.y, saturating_sub(drawn.y, 1))},
        .target = std::nullopt,
    };
    return {};
}

std::expected<std::string, std::string> UiGrids::quick_move_line(std::string_view grid, std::string_view item) const {
    const UiGridView* source = view(grid);
    if (source == nullptr) {
        return std::unexpected(unknown(grid));
    }
    const UiGridItem* found = source->item(item);
    if (found == nullptr) {
        return std::unexpected(no_item(grid, item));
    }
    if (!source->is_cells()) {
        return std::unexpected("window `" + std::string(grid) +
                               "` is a slot window; quick move works between cell windows");
    }
    std::vector<GridViewRef> others = views();
    std::erase_if(others, [&](const GridViewRef& ref) { return ref.id == grid || !ref.view->is_cells(); });
    // Already by id, so a stable sort by order gives (order, id).
    std::ranges::stable_sort(others, {}, [](const GridViewRef& ref) { return ref.view->order; });
    if (others.empty()) {
        return std::unexpected("no other cell window is shown to move `" + std::string(item) + "` from `" +
                               std::string(grid) + "` into");
    }
    for (const GridViewRef& ref : others) {
        if (const std::optional<FreeSpot> spot = first_free_spot(*ref.view, found->size)) {
            return drop_command_line(*ref.view, item, spot->x, spot->y, spot->rotated);
        }
    }
    return std::unexpected("no other cell window has room for `" + std::string(item) + "`");
}

std::string UiGrids::unknown(std::string_view grid) const {
    std::string shown;
    for (const auto& [id, window] : views_) {
        shown += shown.empty() ? "\"" : ", \"";
        shown += id + "\"";
    }
    return "grid window `" + std::string(grid) + "` is not shown; shown windows: [" + shown + "]";
}

void add_ui_grid_contract(App& app) {
    if (app.world().try_resource<GridContractDeclared>() != nullptr) {
        return;
    }
    app.insert_resource(GridContractDeclared{});
    app.world().init_resource<UiGrids>();
    app.declare_set(Schedule::Update, {.id = std::string(write_grid_views_set), .after = {}, .before = {}});
    app.declare_set(
        Schedule::Update,
        {.id = std::string(read_grid_views_set), .after = {std::string(write_grid_views_set)}, .before = {}});
}

}  // namespace retreat::engine_api
