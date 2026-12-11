#include "ui_model.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace retreat_spike_ui {
namespace {

constexpr float menu_padding = 10.0F;
constexpr float hud_bar_width = 320.0F;
constexpr float hud_bar_height = 20.0F;
constexpr float hud_line_height = 24.0F;
constexpr float hud_panel_width = 380.0F;

const GridView* find_grid(const std::vector<GridView>& grids, const std::string& id) {
    const auto found = std::ranges::find(grids, id, &GridView::id);
    return found == grids.end() ? nullptr : &*found;
}

std::string pixels(float value) {
    return std::to_string(std::lround(value)) + "px";
}

UiElement box(const std::string& layer, const std::string& id, const std::string& classes, Rect rect) {
    return {.layer = layer, .id = id, .tag = "div", .classes = classes, .rect = rect};
}

void add_panels(const UiModel& model, UiScene& scene) {
    const auto name_of = [&model](const std::string& action) {
        const auto found = model.key_names.find(action);
        return found == model.key_names.end() ? std::string{"?"} : found->second;
    };
    for (const PanelLayout& layout : scene.panels) {
        const auto panel = std::ranges::find(model.panels, layout.panel, &Panel::id);
        const Rect frame{.left = layout.bounds.left - menu_padding,
                         .top = layout.bounds.top - menu_padding,
                         .width = layout.bounds.width + 2.0F * menu_padding,
                         .height = layout.bounds.height + 2.0F * menu_padding};
        // As in the Rust build: only a centered menu has a frame; a corner panel's title stands alone.
        if (panel->anchor == PanelAnchor::Center) {
            scene.elements.push_back(box("panels", "frame-" + layout.panel, "frame", frame));
        }
        if (layout.title.height > 0.0F) {
            UiElement title = box("panels", "title-" + layout.panel, "title", layout.title);
            title.text = panel->title;
            scene.elements.push_back(title);
        }
        for (const SlotRect& slot : layout.fields) {
            const auto field = std::ranges::find(panel->fields, slot.id, &TextField::id);
            UiElement input = box("panels", "field-" + layout.panel + "-" + slot.id, "text", slot.rect);
            input.tag = "input";
            input.panel = layout.panel;
            input.field = slot.id;
            input.max_chars = field->max_chars;
            input.style = "line-height: " + pixels(slot.rect.height - 2.0F) + ";";
            scene.elements.push_back(input);
            const auto text = model.field_texts.find(layout.panel + "/" + slot.id);
            if (text == model.field_texts.end() || text->second.empty()) {
                UiElement hint = box("panels", "hint-" + layout.panel + "-" + slot.id, "placeholder",
                                     {.left = slot.rect.left + 10.0F,
                                      .top = slot.rect.top,
                                      .width = slot.rect.width - 10.0F,
                                      .height = slot.rect.height});
                hint.text = field->placeholder;
                hint.style = "line-height: " + pixels(slot.rect.height) + ";";
                scene.elements.push_back(hint);
            }
        }
        for (const SlotRect& slot : layout.buttons) {
            const auto entry = std::ranges::find(panel->entries, slot.id, &ButtonEntry::id);
            UiElement button = box("panels", "button-" + layout.panel + "-" + slot.id, "", slot.rect);
            button.tag = "button";
            button.text = fill_key_labels(entry->label, name_of);
            button.command = entry->command_line;
            button.style = "line-height: " + pixels(slot.rect.height) + ";";
            scene.elements.push_back(button);
        }
    }
}

/// The text block at the top center; zero height without lines.
Rect hud_text_rect(const UiModel& model) {
    const float height =
        model.hud.lines.empty() ? 0.0F : static_cast<float>(model.hud.lines.size()) * hud_line_height + 12.0F;
    return {.left = model.viewport.x / 2.0F - hud_panel_width / 2.0F,
            .top = PANEL_MARGIN,
            .width = hud_panel_width,
            .height = height};
}

/// Item windows go below the top panels and the top HUD text.
float reserved_top(const UiModel& model, const std::vector<PanelLayout>& panels) {
    const Rect hud = hud_text_rect(model);
    return std::max(top_area_bottom(model.panels, panels), hud.height > 0.0F ? hud.top + hud.height : 0.0F);
}

void add_hud(const UiModel& model, UiScene& scene) {
    const float center = model.viewport.x / 2.0F;
    if (!model.hud.lines.empty()) {
        const Rect panel = hud_text_rect(model);
        scene.elements.push_back(box("hud", "hud-panel", "hud", panel));
        for (std::size_t i = 0; i < model.hud.lines.size(); ++i) {
            UiElement line = box("hud", "hud-line-" + std::to_string(i), "hud-text",
                                 {.left = panel.left,
                                  .top = panel.top + 6.0F + static_cast<float>(i) * hud_line_height,
                                  .width = panel.width,
                                  .height = hud_line_height});
            line.text = model.hud.lines[i];
            line.style = "text-align: center; line-height: " + pixels(hud_line_height) + ";";
            scene.elements.push_back(line);
        }
    }
    float top = model.viewport.y - PANEL_MARGIN - hud_bar_height;
    for (const auto& bar : std::views::reverse(model.hud.bars)) {
        const Rect frame{
            .left = center - hud_bar_width / 2.0F, .top = top, .width = hud_bar_width, .height = hud_bar_height};
        scene.elements.push_back(box("hud", "bar-" + bar.id, "bar", frame));
        scene.elements.push_back(box("hud", "fill-" + bar.id, "fill " + bar.id,
                                     {.left = frame.left + 2.0F,
                                      .top = frame.top + 2.0F,
                                      .width = (frame.width - 4.0F) * std::clamp(bar.fraction, 0.0F, 1.0F),
                                      .height = frame.height - 4.0F}));
        UiElement text = box("hud", "bar-text-" + bar.id, "bar-text", frame);
        text.text = bar.text;
        text.style = "line-height: " + pixels(hud_bar_height) + ";";
        scene.elements.push_back(text);
        top -= hud_bar_height + 4.0F;
    }
}

UiElement item_element(const std::string& layer, const std::string& id, const GridItem& item, Rect rect) {
    UiElement element = box(
        layer, id, "item",
        {.left = rect.left + 2.0F, .top = rect.top + 2.0F, .width = rect.width - 4.0F, .height = rect.height - 4.0F});
    element.text = item.label;
    element.style = "border-color: " + item.color + "; background-color: " + item.color +
                    "50; line-height: " + pixels(std::min(rect.height - 8.0F, 20.0F)) + ";";
    return element;
}

void add_grids(const UiModel& model, UiScene& scene) {
    for (const GridWindow& window : scene.grids.windows) {
        const GridView& view = *find_grid(model.grids, window.grid);
        scene.elements.push_back(box("grids", "window-" + view.id, "frame", window.rect));
        UiElement title = box("grids", "window-title-" + view.id, "title",
                              {.left = window.title.left,
                               .top = window.title.top + 2.0F,
                               .width = window.title.width,
                               .height = window.title.height});
        title.text = view.title;
        title.style = "line-height: " + pixels(window.title.height) + ";";
        scene.elements.push_back(title);
        for (int y = 0; y < view.rows; ++y) {
            for (int x = 0; x < view.columns; ++x) {
                const Rect cell{.left = window.cells.left + static_cast<float>(x) * scene.grids.cell,
                                .top = window.cells.top + static_cast<float>(y) * scene.grids.cell,
                                .width = scene.grids.cell,
                                .height = scene.grids.cell};
                scene.elements.push_back(
                    box("grids", "cell-" + view.id + "-" + std::to_string(x) + "-" + std::to_string(y), "cell", cell));
            }
        }
        for (const GridItem& item : view.items) {
            if (model.drag && model.drag->grid == view.id && model.drag->item == item.id) {
                continue;  // it is drawn under the pointer
            }
            scene.elements.push_back(item_element("grids", "item-" + view.id + "-" + item.id, item,
                                                  item_rect(window, scene.grids.cell, item)));
        }
    }
}

void add_overlay(const UiModel& model, UiScene& scene) {
    const float cell = scene.grids.cell;
    if (model.drag) {
        const GridView* source = find_grid(model.grids, model.drag->grid);
        GridItem dragged = *source->item(model.drag->item);
        dragged.rotated = model.drag->rotated;
        const Cell size = dragged.drawn_size();
        if (model.drag->target) {
            const auto& [grid, at] = *model.drag->target;
            const GridWindow* window = scene.grids.window(grid);
            const bool fits = fits_at(*find_grid(model.grids, grid),
                                      grid == model.drag->grid ? model.drag->item : std::string{}, size, at);
            scene.elements.push_back(box("overlay", "preview", fits ? "preview" : "preview blocked",
                                         {.left = window->cells.left + static_cast<float>(at.x) * cell,
                                          .top = window->cells.top + static_cast<float>(at.y) * cell,
                                          .width = static_cast<float>(size.x) * cell,
                                          .height = static_cast<float>(size.y) * cell}));
        }
        UiElement ghost =
            item_element("overlay", "ghost", dragged,
                         {.left = model.pointer.x - (static_cast<float>(model.drag->grab.x) + 0.5F) * cell,
                          .top = model.pointer.y - (static_cast<float>(model.drag->grab.y) + 0.5F) * cell,
                          .width = static_cast<float>(size.x) * cell,
                          .height = static_cast<float>(size.y) * cell});
        ghost.classes = "item ghost";
        scene.elements.push_back(ghost);
        return;
    }
    if (!model.hover) {
        return;
    }
    const GridView* view = find_grid(model.grids, model.hover->grid);
    const GridItem* item = view == nullptr ? nullptr : view->item(model.hover->item);
    const GridWindow* window = scene.grids.window(model.hover->grid);
    if (item == nullptr || window == nullptr || item->tooltip.empty()) {
        return;
    }
    const Rect tooltip = tooltip_rect(item_rect(*window, cell, *item), item->tooltip.size(), model.viewport);
    scene.elements.push_back(box("overlay", "tooltip", "tooltip", tooltip));
    for (std::size_t i = 0; i < item->tooltip.size(); ++i) {
        UiElement line = box("overlay", "tooltip-line-" + std::to_string(i), "tooltip-line",
                             {.left = tooltip.left + 10.0F,
                              .top = tooltip.top + GRID_PADDING + static_cast<float>(i) * TOOLTIP_LINE_HEIGHT,
                              .width = tooltip.width - 20.0F,
                              .height = TOOLTIP_LINE_HEIGHT});
        line.text = item->tooltip[i];
        line.style =
            "line-height: " + pixels(TOOLTIP_LINE_HEIGHT) + ";" + (i == 0 ? " color: " + item->color + ";" : "");
        scene.elements.push_back(line);
    }
}

/// The window and item under `point`.
std::optional<std::pair<const GridView*, const GridItem*>> item_under(const UiModel& model, const GridLayout& layout,
                                                                      Vec2 point) {
    for (const GridWindow& window : layout.windows) {
        const GridView* view = find_grid(model.grids, window.grid);
        if (const GridItem* item = item_at(*view, window, layout.cell, point)) {
            return std::pair{view, item};
        }
    }
    return std::nullopt;
}

GridLayout grid_layout(const UiModel& model) {
    const auto panels = stack_panels(model.panels, model.viewport);
    return compute_grid_layout(model.grids, model.viewport, reserved_top(model, panels));
}

}  // namespace

float top_area_bottom(const std::vector<Panel>& panels, const std::vector<PanelLayout>& layouts) {
    float bottom = 0.0F;
    for (const PanelLayout& layout : layouts) {
        const auto panel = std::ranges::find(panels, layout.panel, &Panel::id);
        if (panel->anchor == PanelAnchor::TopLeft || panel->anchor == PanelAnchor::TopRight) {
            bottom = std::max(bottom, layout.bounds.top + layout.bounds.height + menu_padding);
        }
    }
    return bottom;
}

UiScene build_scene(const UiModel& model) {
    UiScene scene;
    scene.panels = stack_panels(model.panels, model.viewport);
    scene.grids = compute_grid_layout(model.grids, model.viewport, reserved_top(model, scene.panels));
    add_panels(model, scene);
    add_hud(model, scene);
    add_grids(model, scene);
    add_overlay(model, scene);
    return scene;
}

void drag_press(UiModel& model, Vec2 point) {
    model.pointer = point;
    const GridLayout layout = grid_layout(model);
    const auto hit = item_under(model, layout, point);
    if (!hit) {
        return;
    }
    const auto [view, item] = *hit;
    const GridWindow& window = *layout.window(view->id);
    const Cell at = *cell_at(window, layout.cell, point);
    model.drag = Drag{.grid = view->id,
                      .item = item->id,
                      .rotated = item->rotated,
                      .grab = {.x = at.x - item->x, .y = at.y - item->y}};
    model.hover.reset();
    drag_move(model, point);
}

void drag_move(UiModel& model, Vec2 point) {
    model.pointer = point;
    const GridLayout layout = grid_layout(model);
    if (!model.drag) {
        const auto hit = item_under(model, layout, point);
        model.hover = hit ? std::optional<Hover>(Hover{.grid = hit->first->id, .item = hit->second->id}) : std::nullopt;
        return;
    }
    GridItem dragged = *find_grid(model.grids, model.drag->grid)->item(model.drag->item);
    dragged.rotated = model.drag->rotated;
    model.drag->target.reset();
    for (const GridWindow& window : layout.windows) {
        if (const auto cell = cell_at(window, layout.cell, point)) {
            const GridView& view = *find_grid(model.grids, window.grid);
            model.drag->target = {window.grid, drop_origin(view, *cell, model.drag->grab, dragged.drawn_size())};
        }
    }
}

void drag_rotate(UiModel& model) {
    if (model.drag) {
        rotate_drag(*model.drag, *find_grid(model.grids, model.drag->grid)->item(model.drag->item));
        drag_move(model, model.pointer);
    }
}

std::optional<std::string> drag_release(UiModel& model) {
    if (!model.drag) {
        return std::nullopt;
    }
    const Drag drag = *model.drag;
    model.drag.reset();
    if (!drag.target) {
        return std::nullopt;
    }
    const auto& [grid, at] = *drag.target;
    const GridItem& item = *find_grid(model.grids, drag.grid)->item(drag.item);
    const GridView& view = *find_grid(model.grids, grid);
    const bool same_place = grid == drag.grid && at.x == item.x && at.y == item.y && drag.rotated == item.rotated;
    // Whether it may land there is the command's decision (a swap, a stack): `fits_at` only colours
    // the preview.
    if (same_place) {
        return std::nullopt;
    }
    return drop_command_line(view, drag.item, at, drag.rotated);
}

void drag_cancel(UiModel& model) {
    model.drag.reset();
}

std::optional<Vec2> item_point(const UiModel& model, const std::string& grid, const std::string& item, Cell cell) {
    const GridLayout layout = grid_layout(model);
    const GridWindow* window = layout.window(grid);
    const GridView* view = find_grid(model.grids, grid);
    const GridItem* found = view == nullptr ? nullptr : view->item(item);
    if (window == nullptr || found == nullptr) {
        return std::nullopt;
    }
    return Vec2{.x = window->cells.left + (static_cast<float>(found->x + cell.x) + 0.5F) * layout.cell,
                .y = window->cells.top + (static_cast<float>(found->y + cell.y) + 0.5F) * layout.cell};
}

}  // namespace retreat_spike_ui
