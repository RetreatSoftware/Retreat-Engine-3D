// Item grid windows as elements (port of the drawing half of ui_grids.rs): the windows, and above them the drop
// preview, the dragged item or the tooltip. Where everything goes is the contract's pure layout (ui_grid.hpp).
#include "grid_view.hpp"

#include <algorithm>
#include <format>

#include "view_parts.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::GridWindowRect;
using engine_api::SrgbColor;
using engine_api::UiCell;
using engine_api::UiGridItem;
using engine_api::UiGridView;
using engine_api::UiRect;
using engine_api::UiTheme;
using parts::at;
using parts::background;
using parts::element;
using parts::text;

constexpr SrgbColor fits_color{0.2F, 0.8F, 0.3F, 0.45F};
constexpr SrgbColor blocked_color{0.9F, 0.2F, 0.2F, 0.45F};
// How much of an item's look stays while it is dragged away from its place.
constexpr float dragged_source_alpha = 0.35F;
constexpr float ghost_alpha = 0.8F;
constexpr float cell_inset = 1.0F;  // between neighboring cells (the grid lines)
constexpr float slot_inset = 3.0F;  // around an equipment slot, so neighbors read as separate boxes

// `rect` as a child of `origin`, whose border is `border` wide: children are placed inside the border.
UiRect relative(const UiRect& rect, const UiRect& origin, float border = 0.0F) {
    return {.left = rect.left - origin.left - border,
            .top = rect.top - origin.top - border,
            .width = rect.width,
            .height = rect.height};
}

UiRect inset(const UiRect& rect, float by) {
    return {.left = rect.left + by,
            .top = rect.top + by,
            .width = std::max(rect.width - 2.0F * by, 0.0F),
            .height = std::max(rect.height - 2.0F * by, 0.0F)};
}

// The look of `item` filling `rect`: background, icon turned with the item, label. `upright` is the icon's unturned
// size; nullopt fills the rect (a slot).
ViewNode item_look(const ViewInput& input, const UiGridItem& item, std::string key, const UiRect& rect, bool rotated,
                   std::optional<engine_api::UiVec2> upright, float alpha) {
    const UiRect shown = inset(rect, cell_inset);
    const engine_api::UiGridLook& grid = input.theme.grid;
    const float border = grid.item_border_width;
    const auto [fill, edge] = engine_api::item_tile_colors(item.color, grid, alpha);
    std::string style = at(shown) + background(fill);
    if (border > 0.0F) {
        style += std::format("border-width:{}px;border-color:{};", border, css_color(edge));
    }
    ViewNode tile = element(std::move(key), "gitem", std::move(style));
    if (item.image && input.icons.contains(*item.image)) {
        engine_api::UiVec2 size{shown.width, shown.height};
        if (upright && rotated) {
            size = {upright->x - 2.0F * cell_inset, upright->y - 2.0F * cell_inset};
        }
        const UiRect box{.left = (shown.width - size.x) / 2.0F - border,
                         .top = (shown.height - size.y) / 2.0F - border,
                         .width = size.x,
                         .height = size.y};
        std::string icon = at(box) + std::format("decorator:image({}{});image-color:{};", asset_image_prefix,
                                                 *item.image, css_color(SrgbColor::white().with_alpha(alpha)));
        if (rotated && upright) {
            icon += "transform:rotate(90deg);";
        }
        tile.children.push_back(element("icon", "", std::move(icon)));
    }
    if (!item.label.empty()) {
        tile.children.push_back(text("label", "glabel",
                                     std::format("color:{};", css_color(input.theme.text_color.with_alpha(alpha))),
                                     item.label));
    }
    return tile;
}

ViewNode cells_node(const ViewInput& input, const std::string& id, const UiGridView& view, const GridWindowRect& window,
                    float border) {
    const UiTheme& theme = input.theme;
    const float cell = input.grid_layout.cell;
    const std::uint32_t scroll = input.grids.scroll(id);
    const auto inside = [&window](const UiRect& rect) { return relative(rect, window.cells); };
    // Cells are drawn inset on an opaque line color; slots stand on the window itself.
    std::string style = at(relative(window.cells, window.rect, border));
    if (view.is_cells()) {
        style += background(theme.grid.line);
    }
    ViewNode cells = element("cells", "gcells", std::move(style));
    if (view.is_cells()) {
        for (std::uint32_t row = scroll; row < scroll + view.shown_rows(); ++row) {
            for (std::uint32_t column = 0; column < view.columns; ++column) {
                const UiRect rect = engine_api::cells_rect(window, cell, scroll, column, row, {1, 1});
                cells.children.push_back(element(std::format("cell/{}/{}", column, row), "gcell",
                                                 at(inset(inside(rect), cell_inset)) + background(theme.grid.cell)));
            }
        }
    } else {
        std::size_t index = 0;
        for (const engine_api::UiGridSlot& slot : *view.slots) {
            const UiRect rect = engine_api::cells_rect(window, cell, scroll, slot.x, slot.y, slot.size);
            std::string slot_style = at(inset(inside(rect), slot_inset)) + background(theme.grid.slot);
            if (theme.grid.slot_border_width > 0.0F) {
                slot_style += std::format("border-width:{}px;border-color:{};", theme.grid.slot_border_width,
                                          css_color(theme.grid.slot_border));
            }
            ViewNode box = element(std::format("slot/{}", index++), "gslot", std::move(slot_style));
            // With art the label sits inside the art's slice, clear of its corner marks.
            const float label_inset = theme.art.slot ? std::max(theme.art.slot->slice, 0.0F) : 0.0F;
            box.children.push_back(
                text("label", "gslotlabel",
                     std::format("margin:{}px;color:{};", label_inset, css_color(theme.grid.slot_label)), slot.label));
            cells.children.push_back(std::move(box));
        }
    }
    const auto& drag = input.grids.drag();
    for (const UiGridItem& item : view.items) {
        if (view.is_cells() && (item.y >= scroll + view.shown_rows() || item.y + item.drawn_size().y <= scroll)) {
            continue;
        }
        const UiRect rect = inside(engine_api::item_rect(view, window, cell, scroll, item));
        const bool dragged = drag && drag->grid == id && drag->item == item.id;
        std::optional<engine_api::UiVec2> upright;
        if (view.is_cells()) {
            upright =
                engine_api::UiVec2{static_cast<float>(item.size.x) * cell, static_cast<float>(item.size.y) * cell};
        }
        cells.children.push_back(item_look(input, item, "item/" + item.id, rect, item.rotated, upright,
                                           dragged ? dragged_source_alpha : 1.0F));
    }
    return cells;
}

ViewNode window_node(const ViewInput& input, const std::string& id, const UiGridView& view,
                     const GridWindowRect& window) {
    const UiTheme& theme = input.theme;
    const engine_api::UiFrameLook& look = theme.window;
    const float border = look.border_width;
    ViewNode group = element("grid/" + id, "", "position:absolute;left:0px;top:0px;");
    if (look.shadow) {
        UiRect shadow = window.rect;
        const float by = std::ceil(shadow_spread + shadow_blur);
        shadow = {.left = shadow.left - by,
                  .top = shadow.top - by + shadow_offset_y,
                  .width = shadow.width + 2.0F * by,
                  .height = shadow.height + 2.0F * by};
        group.children.push_back(element("shadow", "gwindow-shadow", at(shadow)));
    }
    if (look.outline_width > 0.0F) {
        group.children.push_back(element("outline", "gwindow-line", at(inset(window.rect, -look.outline_width))));
    }
    ViewNode frame = element("frame", "gwindow", at(window.rect));
    const auto inside = [&window, border](const UiRect& rect) { return relative(rect, window.rect, border); };
    const UiRect title = inside(window.title);
    if (look.header) {
        // The title's band reaches the window's sides and top, with a rule under it.
        const float height = std::max(title.top + title.height, 0.0F);
        const float width = std::max(window.rect.width - 2.0F * border, 0.0F);
        frame.children.push_back(
            element("band", "gband", at({.left = 0.0F, .top = 0.0F, .width = width, .height = height})));
        frame.children.push_back(element(
            "rule", "", at({.left = 0.0F, .top = height, .width = width, .height = 1.0F}) + background(look.border)));
    }
    ViewNode title_box = element("title", look.header ? "gtitlebox" : "", at(title));
    title_box.children.push_back(text("text", "gtitle", "", view.title));
    frame.children.push_back(std::move(title_box));
    if (window.footer) {
        ViewNode footer = element("footer", "", at(inside(*window.footer)));
        footer.children.push_back(text("text", "gfooter", "", view.footer));
        frame.children.push_back(std::move(footer));
    }
    if (window.scrollbar) {
        const UiRect& track = *window.scrollbar;
        frame.children.push_back(element("track", "", at(inside(track)) + background(theme.grid.scroll_track)));
        const auto rows = static_cast<float>(view.rows);
        UiRect thumb = track;
        thumb.top = track.top + track.height * static_cast<float>(input.grids.scroll(id)) / rows;
        thumb.height = std::max(track.height * static_cast<float>(view.shown_rows()) / rows, 4.0F);
        frame.children.push_back(element("thumb", "", at(inside(thumb)) + background(theme.grid.scroll_thumb)));
    }
    frame.children.push_back(cells_node(input, id, view, window, border));
    group.children.push_back(std::move(frame));
    return group;
}

// The preview where the dragged item would land and the item there; over no window, the item under the pointer.
void add_drag(const ViewInput& input, const engine_api::UiGridDrag& drag, ViewNode& overlay) {
    const UiGridView* source = input.grids.view(drag.grid);
    const UiGridItem* item = source != nullptr ? source->item(drag.item) : nullptr;
    if (item == nullptr) {
        return;
    }
    const float cell = input.grid_layout.cell;
    const UiCell size = drag.drawn_size();
    const engine_api::UiVec2 upright{static_cast<float>(drag.size.x) * cell, static_cast<float>(drag.size.y) * cell};
    if (drag.target) {
        const auto& [grid, origin] = *drag.target;
        const UiGridView* view = input.grids.view(grid);
        const GridWindowRect* window = input.grid_layout.window(grid);
        if (view == nullptr || window == nullptr) {
            return;
        }
        const std::uint32_t scroll = input.grids.scroll(grid);
        UiRect rect{};
        if (view->is_cells()) {
            rect = engine_api::cells_rect(*window, cell, scroll, origin.x, origin.y, size);
        } else if (const auto slots = view->slots.value_or(std::vector<engine_api::UiGridSlot>{});
                   origin.x < slots.size()) {
            const engine_api::UiGridSlot& slot = slots.at(origin.x);
            rect = engine_api::cells_rect(*window, cell, scroll, slot.x, slot.y, slot.size);
        } else {
            return;
        }
        const bool fits = engine_api::fits_at(*view, drag.item, size, origin.x, origin.y);
        overlay.children.push_back(element("preview", "", at(rect) + background(fits ? fits_color : blocked_color)));
        overlay.children.push_back(item_look(input, *item, "ghost", rect, drag.rotated,
                                             view->is_cells() ? std::optional(upright) : std::nullopt, ghost_alpha));
    } else if (input.pointer) {
        const UiRect rect{.left = input.pointer->x - (static_cast<float>(drag.grab.x) + 0.5F) * cell,
                          .top = input.pointer->y - (static_cast<float>(drag.grab.y) + 0.5F) * cell,
                          .width = static_cast<float>(size.x) * cell,
                          .height = static_cast<float>(size.y) * cell};
        overlay.children.push_back(item_look(input, *item, "ghost", rect, drag.rotated, upright, ghost_alpha));
    }
}

void add_tooltip(const ViewInput& input, ViewNode& overlay) {
    const auto& hovered = input.grids.hovered();
    if (!hovered) {
        return;
    }
    const UiGridView* view = input.grids.view(hovered->first);
    const GridWindowRect* window = input.grid_layout.window(hovered->first);
    const UiGridItem* item = view != nullptr ? view->item(hovered->second) : nullptr;
    if (window == nullptr || item == nullptr || item->tooltip.empty()) {
        return;
    }
    const UiRect anchor =
        engine_api::item_rect(*view, *window, input.grid_layout.cell, input.grids.scroll(hovered->first), *item);
    const UiRect rect = engine_api::tooltip_rect(anchor, item->tooltip.size(), input.viewport);
    const UiTheme& theme = input.theme;
    const SrgbColor edge = engine_api::tooltip_border(item->tooltip.front().color, theme);
    ViewNode tip = element("tooltip", "gtooltip", at(rect) + std::format("border-color:{};", css_color(edge)));
    const float border = theme.tooltip.border_width;
    std::size_t index = 0;
    for (const engine_api::UiTooltipLine& line : item->tooltip) {
        const UiRect box{
            .left = engine_api::grid_padding - border,
            .top = engine_api::grid_padding + static_cast<float>(index) * engine_api::tooltip_line_height - border,
            .width = rect.width - 2.0F * engine_api::grid_padding,
            .height = engine_api::tooltip_line_height};
        ViewNode row = element(std::format("line/{}", index), "", at(box));
        // The first line is the tooltip's title (an item's name): the title font.
        row.children.push_back(text("text", index == 0 ? "gtiptitle" : "gtipline",
                                    std::format("color:{};", css_color(line.color)), line.text));
        tip.children.push_back(std::move(row));
        ++index;
    }
    overlay.children.push_back(std::move(tip));
}

}  // namespace

void add_grids(const ViewInput& input, ViewNode& root) {
    for (const GridWindowRect& window : input.grid_layout.windows) {
        if (const UiGridView* view = input.grids.view(window.grid)) {
            root.children.push_back(window_node(input, window.grid, *view, window));
        }
    }
    ViewNode overlay = element("grid-overlay", "", "position:absolute;left:0px;top:0px;");
    if (input.grids.drag()) {
        add_drag(input, *input.grids.drag(), overlay);
    } else {
        add_tooltip(input, overlay);
    }
    root.children.push_back(std::move(overlay));
}

}  // namespace retreat::engine_ui
