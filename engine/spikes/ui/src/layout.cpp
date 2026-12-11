#include "layout.hpp"

#include <algorithm>

namespace retreat_spike_ui {
namespace {

constexpr std::string_view key_prefix = "{key:";

void shift_down(PanelLayout& layout, float by) {
    layout.bounds.top += by;
    layout.title.top += by;
    for (SlotRect& field : layout.fields) {
        field.rect.top += by;
    }
    for (SlotRect& button : layout.buttons) {
        button.rect.top += by;
    }
}

}  // namespace

PanelLayout compute_panel_layout(const Panel& panel, Vec2 viewport) {
    std::vector<const ButtonEntry*> entries;
    for (const ButtonEntry& entry : panel.entries) {
        if (!entry.hidden) {
            entries.push_back(&entry);
        }
    }
    PanelLayout layout;
    layout.panel = panel.id;
    if (panel.fields.empty() && entries.empty()) {
        return layout;
    }
    const auto count = static_cast<float>(panel.fields.size() + entries.size());
    const bool has_title = !panel.title.empty();
    const float title_block = has_title ? TITLE_HEIGHT + PANEL_GAP : 0.0F;
    const bool row = panel.direction == PanelDirection::Row;
    float width = 0.0F;
    float height = BUTTON_HEIGHT;
    if (row) {
        const float room = viewport.x - 2.0F * PANEL_MARGIN - PANEL_GAP * (count - 1.0F);
        width = std::clamp(room / count, 0.0F, ROW_MAX_BUTTON_WIDTH);
    } else {
        const float room = viewport.y - 2.0F * PANEL_MARGIN - title_block - PANEL_GAP * (count - 1.0F);
        width = std::clamp(viewport.x - 2.0F * PANEL_MARGIN, 0.0F, COLUMN_BUTTON_WIDTH);
        height = std::clamp(room / count, MIN_BUTTON_HEIGHT, BUTTON_HEIGHT);
    }
    const float slots_width = row ? count * width + PANEL_GAP * (count - 1.0F) : width;
    const float slots_height = row ? height : count * height + PANEL_GAP * (count - 1.0F);
    const Vec2 size{.x = slots_width, .y = title_block + slots_height};
    Vec2 origin;
    switch (panel.anchor) {
        case PanelAnchor::TopLeft:
            origin = {.x = PANEL_MARGIN, .y = PANEL_MARGIN};
            break;
        case PanelAnchor::TopRight:
            origin = {.x = viewport.x - PANEL_MARGIN - size.x, .y = PANEL_MARGIN};
            break;
        case PanelAnchor::BottomLeft:
            origin = {.x = PANEL_MARGIN, .y = viewport.y - PANEL_MARGIN - size.y};
            break;
        case PanelAnchor::Center:
            origin = {.x = (viewport.x - size.x) / 2.0F, .y = (viewport.y - size.y) / 2.0F};
            break;
    }
    layout.bounds = {.left = origin.x, .top = origin.y, .width = size.x, .height = size.y};
    if (has_title) {
        layout.title = {.left = origin.x, .top = origin.y, .width = size.x, .height = TITLE_HEIGHT};
    }
    std::size_t index = 0;
    const auto slot = [&]() {
        const auto step = static_cast<float>(index++);
        return row ? Rect{.left = origin.x + step * (width + PANEL_GAP),
                          .top = origin.y + title_block,
                          .width = width,
                          .height = height}
                   : Rect{.left = origin.x,
                          .top = origin.y + title_block + step * (height + PANEL_GAP),
                          .width = width,
                          .height = height};
    };
    for (const TextField& field : panel.fields) {
        layout.fields.push_back({.id = field.id, .rect = slot()});
    }
    for (const ButtonEntry* entry : entries) {
        layout.buttons.push_back({.id = entry->id, .rect = slot()});
    }
    return layout;
}

std::vector<PanelLayout> stack_panels(const std::vector<Panel>& panels, Vec2 viewport) {
    std::vector<const Panel*> ordered;
    for (const Panel& panel : panels) {
        if (panel.visible) {
            ordered.push_back(&panel);
        }
    }
    std::ranges::sort(ordered, {}, [](const Panel* panel) { return panel->id; });
    float below_left = 0.0F;
    float below_right = 0.0F;
    float above_bottom_left = 0.0F;
    std::vector<PanelLayout> layouts;
    for (const Panel* panel : ordered) {
        PanelLayout layout = compute_panel_layout(*panel, viewport);
        if (layout.empty()) {
            continue;
        }
        const float height = layout.bounds.height + PANEL_GAP;
        if (panel->anchor == PanelAnchor::TopLeft) {
            shift_down(layout, below_left);
            below_left += height;
        } else if (panel->anchor == PanelAnchor::TopRight) {
            shift_down(layout, below_right);
            below_right += height;
        } else if (panel->anchor == PanelAnchor::BottomLeft) {
            shift_down(layout, -above_bottom_left);
            above_bottom_left += height;
        }
        layouts.push_back(std::move(layout));
    }
    return layouts;
}

std::vector<std::string> key_label_actions(std::string_view text) {
    std::vector<std::string> actions;
    for (std::size_t at = text.find(key_prefix); at != std::string_view::npos; at = text.find(key_prefix, at + 1)) {
        const std::size_t start = at + key_prefix.size();
        const std::size_t end = text.find('}', start);
        if (end != std::string_view::npos) {
            actions.emplace_back(text.substr(start, end - start));
        }
    }
    return actions;
}

std::string fill_key_labels(std::string_view text, const std::function<std::string(const std::string&)>& key_name) {
    std::string filled{text};
    for (const std::string& action : key_label_actions(text)) {
        const std::string placeholder = std::string{key_prefix} + action + "}";
        const std::string name = key_name(action);
        for (std::size_t at = filled.find(placeholder); at != std::string::npos; at = filled.find(placeholder)) {
            filled.replace(at, placeholder.size(), name);
        }
    }
    return filled;
}

}  // namespace retreat_spike_ui
