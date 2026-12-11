#include "grid.hpp"

#include <algorithm>
#include <cmath>

namespace retreat_spike_ui {
namespace {

float window_width(const GridView& view, float cell) {
    return static_cast<float>(view.columns) * cell + 2.0F * GRID_PADDING;
}

float window_height(const GridView& view, float cell) {
    return GRID_TITLE_HEIGHT + static_cast<float>(view.rows) * cell + 2.0F * GRID_PADDING;
}

}  // namespace

const GridItem* GridView::item(std::string_view item_id) const {
    const auto found = std::ranges::find(items, item_id, &GridItem::id);
    return found == items.end() ? nullptr : &*found;
}

const GridWindow* GridLayout::window(std::string_view grid) const {
    const auto found = std::ranges::find(windows, grid, &GridWindow::grid);
    return found == windows.end() ? nullptr : &*found;
}

GridLayout compute_grid_layout(const std::vector<GridView>& views, Vec2 viewport, float reserved_top) {
    std::vector<const GridView*> ordered;
    ordered.reserve(views.size());
    for (const GridView& view : views) {
        ordered.push_back(&view);
    }
    std::ranges::sort(ordered, [](const GridView* a, const GridView* b) {
        return a->order != b->order ? a->order < b->order : a->id < b->id;
    });
    GridLayout layout;
    if (ordered.empty()) {
        return layout;
    }
    const float room_top = std::clamp(reserved_top, 0.0F, viewport.y);
    const float room_height = viewport.y - room_top;
    const float gaps = GRID_WINDOW_GAP * static_cast<float>(ordered.size() + 1);
    int whole = static_cast<int>(GRID_CELL);
    for (; whole > static_cast<int>(MIN_GRID_CELL); --whole) {
        const auto cell = static_cast<float>(whole);
        float width = 0.0F;
        float height = 0.0F;
        for (const GridView* view : ordered) {
            width += window_width(*view, cell);
            height = std::max(height, window_height(*view, cell));
        }
        if (width + gaps <= viewport.x && height + 2.0F * GRID_WINDOW_GAP <= room_height) {
            break;
        }
    }
    const auto cell = static_cast<float>(whole);
    layout.cell = cell;
    float total = GRID_WINDOW_GAP * static_cast<float>(ordered.size() - 1);
    float tallest = 0.0F;
    for (const GridView* view : ordered) {
        total += window_width(*view, cell);
        tallest = std::max(tallest, window_height(*view, cell));
    }
    float left = std::floor(std::max((viewport.x - total) / 2.0F, GRID_WINDOW_GAP));
    const float top = std::floor(room_top + std::max((room_height - tallest) / 2.0F, GRID_WINDOW_GAP));
    for (const GridView* view : ordered) {
        const float width = window_width(*view, cell);
        GridWindow window;
        window.grid = view->id;
        window.rect = {.left = left, .top = top, .width = width, .height = window_height(*view, cell)};
        window.title = {
            .left = left + GRID_PADDING, .top = top, .width = width - 2.0F * GRID_PADDING, .height = GRID_TITLE_HEIGHT};
        window.cells = {.left = left + GRID_PADDING,
                        .top = top + GRID_TITLE_HEIGHT + GRID_PADDING,
                        .width = static_cast<float>(view->columns) * cell,
                        .height = static_cast<float>(view->rows) * cell};
        layout.windows.push_back(window);
        left += width + GRID_WINDOW_GAP;
    }
    return layout;
}

Rect item_rect(const GridWindow& window, float cell, const GridItem& item) {
    const Cell size = item.drawn_size();
    return {.left = window.cells.left + static_cast<float>(item.x) * cell,
            .top = window.cells.top + static_cast<float>(item.y) * cell,
            .width = static_cast<float>(size.x) * cell,
            .height = static_cast<float>(size.y) * cell};
}

std::optional<Cell> cell_at(const GridWindow& window, float cell, Vec2 point) {
    if (!window.cells.contains(point)) {
        return std::nullopt;
    }
    return Cell{.x = static_cast<int>(std::floor((point.x - window.cells.left) / cell)),
                .y = static_cast<int>(std::floor((point.y - window.cells.top) / cell))};
}

const GridItem* item_at(const GridView& view, const GridWindow& window, float cell, Vec2 point) {
    if (!window.cells.contains(point)) {
        return nullptr;
    }
    const auto found = std::ranges::find_if(
        view.items, [&](const GridItem& item) { return item_rect(window, cell, item).contains(point); });
    return found == view.items.end() ? nullptr : &*found;
}

Cell drop_origin(const GridView& view, Cell cell, Cell grab, Cell size) {
    const Cell kept{.x = std::min(grab.x, size.x - 1), .y = std::min(grab.y, size.y - 1)};
    return {.x = std::clamp(cell.x - kept.x, 0, std::max(view.columns - size.x, 0)),
            .y = std::clamp(cell.y - kept.y, 0, std::max(view.rows - size.y, 0))};
}

bool fits_at(const GridView& view, std::string_view moving, Cell size, Cell at) {
    if (at.x < 0 || at.y < 0 || at.x + size.x > view.columns || at.y + size.y > view.rows) {
        return false;
    }
    return std::ranges::all_of(view.items, [&](const GridItem& other) {
        const Cell other_size = other.drawn_size();
        return other.id == moving || at.x + size.x <= other.x || other.x + other_size.x <= at.x ||
               at.y + size.y <= other.y || other.y + other_size.y <= at.y;
    });
}

void rotate_drag(Drag& drag, const GridItem& item) {
    drag.rotated = !drag.rotated;
    const Cell size = drag.rotated ? Cell{.x = item.height, .y = item.width} : Cell{.x = item.width, .y = item.height};
    drag.grab = {.x = std::min(drag.grab.y, size.x - 1), .y = std::min(drag.grab.x, size.y - 1)};
}

std::string drop_command_line(const GridView& view, std::string_view item, Cell at, bool rotated) {
    return view.drop_command + " " + std::string{item} + " " + std::to_string(at.x) + " " + std::to_string(at.y) +
           (rotated ? " 1" : " 0");
}

Rect tooltip_rect(Rect item, std::size_t lines, Vec2 viewport) {
    const float height = static_cast<float>(lines) * TOOLTIP_LINE_HEIGHT + 2.0F * GRID_PADDING;
    float left = item.left + item.width + GRID_PADDING;
    if (left + TOOLTIP_WIDTH > viewport.x) {
        left = item.left - GRID_PADDING - TOOLTIP_WIDTH;
    }
    return {.left = std::clamp(left, 0.0F, std::max(viewport.x - TOOLTIP_WIDTH, 0.0F)),
            .top = std::clamp(item.top, 0.0F, std::max(viewport.y - height, 0.0F)),
            .width = TOOLTIP_WIDTH,
            .height = height};
}

}  // namespace retreat_spike_ui
