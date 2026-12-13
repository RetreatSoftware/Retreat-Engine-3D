#include "retreat_engine_api/ui_hud.hpp"

#include <algorithm>
#include <cmath>

#include "retreat_engine_api/error.hpp"

namespace retreat::engine_api {

HudKind HudKind::text(float font_size) {
    HudKind kind;
    kind.font_size = font_size;
    return kind;
}
HudKind HudKind::crosshair(float size) {
    HudKind kind;
    kind.type = Type::Crosshair;
    kind.size = UiVec2(size, size);
    return kind;
}
HudKind HudKind::bar(float width, float height, std::string stack) {
    HudKind kind;
    kind.type = Type::Bar;
    kind.size = UiVec2(width, height);
    kind.stack = std::move(stack);
    return kind;
}
HudKind HudKind::badge(float size, std::string stack) {
    HudKind kind;
    kind.type = Type::Badge;
    kind.size = UiVec2(size, size);
    kind.stack = std::move(stack);
    return kind;
}
HudKind HudKind::map(float size) {
    HudKind kind;
    kind.type = Type::Map;
    kind.size = UiVec2(size, size);
    return kind;
}

void UiHud::add(HudWidget widget) {
    const bool one_word = !widget.id.empty() && std::ranges::none_of(widget.id, [](char character) {
        return character == ' ' || character == '\t' || character == '\n' || character == '\r';
    });
    if (!one_word) {
        throw FatalError("register_hud_widget: invalid widget id `" + widget.id + "`; an id is one word like `health`");
    }
    if (widget.kind.type == HudKind::Type::Badge) {
        for (const auto& [id, state] : widgets_) {
            if (state.widget.kind.type == HudKind::Type::Badge && state.widget.kind.stack == widget.kind.stack) {
                throw FatalError("register_hud_widget: badges `" + id + "` and `" + widget.id +
                                 "` both name the stack `" + widget.kind.stack + "`; a stack has one badge");
            }
        }
    }
    HudState state;
    state.visible = widget.visible;
    const std::string id = widget.id;
    state.widget = std::move(widget);
    if (!widgets_.emplace(id, std::move(state)).second) {
        throw FatalError("register_hud_widget: widget `" + id + "` is registered twice; widget ids must be unique");
    }
}

std::vector<const HudState*> UiHud::widgets() const {
    std::vector<const HudState*> out;
    out.reserve(widgets_.size());
    for (const auto& [id, state] : widgets_) {
        out.push_back(&state);
    }
    return out;
}

const HudState* UiHud::widget(std::string_view id) const {
    const auto found = widgets_.find(id);
    return found == widgets_.end() ? nullptr : &found->second;
}

std::expected<HudState*, std::string> UiHud::state_mut(std::string_view id) {
    const auto found = widgets_.find(id);
    if (found != widgets_.end()) {
        return &found->second;
    }
    std::string known;
    for (const auto& [name, unused] : widgets_) {
        known += known.empty() ? "" : ", ";
        known += name;
    }
    return std::unexpected("no HUD widget `" + std::string(id) + "`; widgets: " + known);
}

std::expected<void, std::string> UiHud::set_text(std::string_view id, std::string text) {
    const auto state = state_mut(id);
    if (!state) {
        return std::unexpected(state.error());
    }
    (*state)->text = std::move(text);
    return {};
}

std::expected<void, std::string> UiHud::set_visible(std::string_view id, bool visible) {
    const auto state = state_mut(id);
    if (!state) {
        return std::unexpected(state.error());
    }
    (*state)->visible = visible;
    return {};
}

std::expected<void, std::string> UiHud::set_style(std::string_view id, const HudStyle& style) {
    const auto state = state_mut(id);
    if (!state) {
        return std::unexpected(state.error());
    }
    (*state)->style = style;
    return {};
}

std::expected<void, std::string> UiHud::set_fill(std::string_view id, float fill) {
    const auto state = state_mut(id);
    if (!state) {
        return std::unexpected(state.error());
    }
    if ((*state)->widget.kind.type != HudKind::Type::Bar) {
        return std::unexpected("HUD widget `" + std::string(id) + "` is not a bar");
    }
    (*state)->fill = std::isnan(fill) ? 0.0F : std::clamp(fill, 0.0F, 1.0F);
    return {};
}

std::expected<void, std::string> UiHud::set_map(std::string_view id, HudMap map) {
    const auto state = state_mut(id);
    if (!state) {
        return std::unexpected(state.error());
    }
    if ((*state)->widget.kind.type != HudKind::Type::Map) {
        return std::unexpected("HUD widget `" + std::string(id) + "` is not a map");
    }
    (*state)->map = std::move(map);
    return {};
}

HudOccupied hud_occupied_by_panels(const UiPanels& panels, UiVec2 viewport) {
    HudOccupied occupied;
    for (const auto& [id, layout] : panels.layouts(viewport)) {
        const PanelAnchor anchor = panels.panel(id)->anchor;
        const float height = layout.bounds.top + layout.bounds.height - panel_margin;
        if (anchor == PanelAnchor::BottomLeft) {
            occupied.bottom_left = std::max(occupied.bottom_left, viewport.y - layout.bounds.top - panel_margin);
        } else if (anchor == PanelAnchor::TopLeft) {
            occupied.top_left = std::max(occupied.top_left, height);
        } else if (anchor == PanelAnchor::TopRight) {
            occupied.top_right = std::max(occupied.top_right, height);
        }
    }
    return occupied;
}

float top_area_bottom(const UiPanels& panels, const std::vector<const HudState*>& hud, UiVec2 viewport) {
    float bottom = 0.0F;
    for (const auto& [id, layout] : panels.layouts(viewport)) {
        const PanelAnchor anchor = panels.panel(id)->anchor;
        if (anchor != PanelAnchor::Center && anchor != PanelAnchor::BottomLeft) {
            bottom = std::max(bottom, layout.bounds.top + layout.bounds.height);
        }
    }
    for (const HudBlock& block : compute_hud_layout(hud, viewport, hud_occupied_by_panels(panels, viewport))) {
        if (block.anchor == HudAnchor::TopLeft || block.anchor == HudAnchor::TopCenter ||
            block.anchor == HudAnchor::TopRight) {
            bottom = std::max(bottom, block.rect.top + block.rect.height);
        }
    }
    return bottom;
}

float bottom_area_height(const UiPanels& panels, const std::vector<const HudState*>& hud, UiVec2 viewport) {
    float height = 0.0F;
    for (const HudBlock& block : compute_hud_layout(hud, viewport, hud_occupied_by_panels(panels, viewport))) {
        if (block.anchor == HudAnchor::BottomLeft || block.anchor == HudAnchor::BottomCenter ||
            block.anchor == HudAnchor::BottomRight) {
            height = std::max(height, viewport.y - block.rect.top);
        }
    }
    return height;
}

namespace {

// Widgets that go into one block.
struct Group {
    HudAnchor anchor = HudAnchor::TopLeft;
    std::optional<SrgbColor> panel;
    std::vector<std::pair<std::string, float>> lines;  // (widget id, line height), in id order
    std::string stack;                                 // the bars' stack (empty: not a stack)
    float stack_width = 0.0F;
    std::optional<std::pair<std::string, float>> badge;  // (widget id, size)
};

struct Badge {
    HudAnchor anchor;
    std::string stack;
    std::string id;
    float size;
};

[[nodiscard]] bool at_bottom(HudAnchor anchor) {
    return anchor == HudAnchor::BottomLeft || anchor == HudAnchor::BottomCenter || anchor == HudAnchor::BottomRight;
}

[[nodiscard]] Group* stack_group(std::vector<Group>& groups, HudAnchor anchor, const std::string& stack) {
    for (Group& group : groups) {
        if (group.anchor == anchor && group.stack == stack) {
            return &group;
        }
    }
    return nullptr;
}

[[nodiscard]] Group single(HudAnchor anchor, const std::string& id, float height) {
    Group group;
    group.anchor = anchor;
    group.lines = {{id, height}};
    return group;
}

// Badge and frame side by side, placed at the anchor together.
void place_stack(std::vector<HudBlock>& blocks, const Group& group, UiVec2 viewport, float y, float tall,
                 UiVec2 frame) {
    const float badge_room = group.badge ? group.badge->second + hud_badge_gap : 0.0F;
    const float total = badge_room + frame.x;
    float x = panel_margin;
    if (group.anchor == HudAnchor::TopCenter || group.anchor == HudAnchor::Center ||
        group.anchor == HudAnchor::BottomCenter) {
        x = (viewport.x - total) / 2.0F;
    } else if (group.anchor == HudAnchor::TopRight || group.anchor == HudAnchor::BottomRight) {
        x = viewport.x - panel_margin - total;
    }
    if (group.badge) {
        const float size = group.badge->second;
        const UiRect rect{.left = x, .top = y + (tall - size) / 2.0F, .width = size, .height = size};
        HudBlock block;
        block.anchor = group.anchor;
        block.rect = rect;
        block.lines = {{group.badge->first, rect}};
        blocks.push_back(std::move(block));
    }
    HudBlock block;
    block.anchor = group.anchor;
    block.rect =
        UiRect{.left = x + badge_room, .top = y + (tall - frame.y) / 2.0F, .width = frame.x, .height = frame.y};
    block.stack = true;
    float line_top = block.rect.top + hud_stack_inset;
    for (const auto& [id, height] : group.lines) {
        block.lines.emplace_back(id, UiRect{.left = block.rect.left + hud_stack_inset,
                                            .top = line_top,
                                            .width = group.stack_width,
                                            .height = height});
        line_top += height + hud_stack_gap;
    }
    blocks.push_back(std::move(block));
}

}  // namespace

std::vector<HudBlock> compute_hud_layout(const std::vector<const HudState*>& widgets, UiVec2 viewport,
                                         const HudOccupied& occupied) {
    const float width = std::min(hud_text_width, std::max(viewport.x - 2.0F * panel_margin, 0.0F));
    float crosshair = 0.0F;
    std::vector<HudBlock> blocks;
    std::vector<Group> groups;
    std::vector<Badge> badges;
    for (const HudState* state : widgets) {
        if (!state->is_drawn()) {
            continue;
        }
        const std::string& id = state->widget.id;
        const HudKind& kind = state->widget.kind;
        const HudAnchor anchor = state->widget.anchor;
        switch (kind.type) {
            case HudKind::Type::Crosshair: {
                const float size = kind.size.x;
                crosshair = std::max(crosshair, size);
                HudBlock block;
                block.anchor = HudAnchor::Center;
                block.rect = UiRect{.left = (viewport.x - size) / 2.0F,
                                    .top = (viewport.y - size) / 2.0F,
                                    .width = size,
                                    .height = size};
                block.lines = {{id, block.rect}};
                blocks.push_back(std::move(block));
                break;
            }
            case HudKind::Type::Badge:
                badges.push_back(Badge{.anchor = anchor, .stack = kind.stack, .id = id, .size = kind.size.x});
                break;
            case HudKind::Type::Bar:
            case HudKind::Type::Map: {
                if (kind.type == HudKind::Type::Bar && !kind.stack.empty()) {
                    if (Group* group = stack_group(groups, anchor, kind.stack)) {
                        group->lines.emplace_back(id, kind.size.y);
                        group->stack_width = std::max(group->stack_width, kind.size.x);
                        break;
                    }
                    Group group = single(anchor, id, kind.size.y);
                    group.stack = kind.stack;
                    group.stack_width = kind.size.x;
                    groups.push_back(std::move(group));
                    break;
                }
                // Its own block: nothing joins it (its panel color is its background).
                groups.push_back(single(anchor, id, kind.size.y));
                break;
            }
            case HudKind::Type::Text: {
                const std::optional<SrgbColor>& panel = state->style.panel;
                const float height = kind.font_size * hud_line_height;
                const auto neighbor = std::ranges::find(groups.rbegin(), groups.rend(), anchor, &Group::anchor);
                if (neighbor != groups.rend() && panel && neighbor->panel == panel && neighbor->stack.empty()) {
                    neighbor->lines.emplace_back(id, height);
                } else {
                    Group group = single(anchor, id, height);
                    group.panel = panel;
                    groups.push_back(std::move(group));
                }
                break;
            }
        }
    }
    // Each badge joins its stack (one per stack: UiHud::add); without bars it is not drawn.
    for (const Badge& badge : badges) {
        if (Group* group = stack_group(groups, badge.anchor, badge.stack)) {
            group->badge = std::make_pair(badge.id, badge.size);
        }
    }
    // The next free y of each anchor: downwards from the top, upwards from the bottom.
    const auto below = [](float taken) { return panel_margin + (taken > 0.0F ? taken + panel_gap : 0.0F); };
    float top_left = below(occupied.top_left);
    float top_center = panel_margin;
    float top_right = below(occupied.top_right);
    float center = viewport.y / 2.0F + (crosshair > 0.0F ? crosshair / 2.0F + panel_gap : 0.0F);
    const float bottom_edge = viewport.y - panel_margin;
    float bottom_left = bottom_edge - (occupied.bottom_left > 0.0F ? occupied.bottom_left + panel_gap : 0.0F);
    float bottom_center = bottom_edge;
    float bottom_right = bottom_edge;
    const float left = panel_margin;
    const float middle = (viewport.x - width) / 2.0F;
    const float right = viewport.x - panel_margin - width;
    for (Group& group : groups) {
        const float padding = group.panel ? hud_panel_padding.y : 0.0F;
        float heights = 0.0F;
        for (const auto& [id, height] : group.lines) {
            heights += height;
        }
        const UiVec2 frame(
            group.stack_width + 2.0F * hud_stack_inset,
            heights + hud_stack_gap * (static_cast<float>(group.lines.size()) - 1.0F) + 2.0F * hud_stack_inset);
        const float badge_size = group.badge.value_or(std::pair(std::string(), 0.0F)).second;
        const bool stack = !group.stack.empty();
        const float tall = stack ? std::max(frame.y, badge_size) : heights + 2.0F * padding;
        const auto down = [tall](float& cursor) {
            const float top = cursor;
            cursor += tall + panel_gap;
            return top;
        };
        const auto up = [tall](float& cursor) {
            cursor -= tall;
            const float top = cursor;
            cursor -= panel_gap;
            return top;
        };
        float x = left;
        float y = 0.0F;
        switch (group.anchor) {
            case HudAnchor::TopLeft:
                y = down(top_left);
                break;
            case HudAnchor::TopCenter:
                x = middle;
                y = down(top_center);
                break;
            case HudAnchor::TopRight:
                x = right;
                y = down(top_right);
                break;
            case HudAnchor::Center:
                x = middle;
                y = down(center);
                break;
            case HudAnchor::BottomLeft:
                y = up(bottom_left);
                break;
            case HudAnchor::BottomCenter:
                x = middle;
                y = up(bottom_center);
                break;
            case HudAnchor::BottomRight:
                x = right;
                y = up(bottom_right);
                break;
        }
        // At the bottom the first id sits lowest, as single lines do.
        if (at_bottom(group.anchor)) {
            std::ranges::reverse(group.lines);
        }
        if (stack) {
            place_stack(blocks, group, viewport, y, tall, frame);
            continue;
        }
        HudBlock block;
        block.anchor = group.anchor;
        block.rect = UiRect{.left = x, .top = y, .width = width, .height = tall};
        block.panel = group.panel;
        float line_top = y + padding;
        for (const auto& [id, height] : group.lines) {
            block.lines.emplace_back(id, UiRect{.left = x, .top = line_top, .width = width, .height = height});
            line_top += height;
        }
        blocks.push_back(std::move(block));
    }
    return blocks;
}

void register_hud_widget(App& app, HudWidget widget) {
    app.world().init_resource<UiHud>().add(std::move(widget));
}

}  // namespace retreat::engine_api
