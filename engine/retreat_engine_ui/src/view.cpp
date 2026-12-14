// The element tree: where the Rust build spawned entities (ui_panels.rs, ui_hud.rs, ui_hud_boxes.rs). Every
// position comes from the contract's pure layout functions.
#include "retreat_engine_ui/view.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include "grid_view.hpp"
#include "retreat_engine_api/ui_grid.hpp"
#include "text_edit.hpp"
#include "view_parts.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::HudAnchor;
using engine_api::HudBlock;
using engine_api::HudKind;
using engine_api::HudState;
using engine_api::PanelAnchor;
using engine_api::PanelLayout;
using engine_api::SrgbColor;
using engine_api::UiRect;
using engine_api::UiTheme;
using parts::at;
using parts::background;
using parts::element;
using parts::text;

constexpr float crosshair_thickness = 2.0F;

UiRect box_of(float left, float top, float width, float height) {
    return {.left = left, .top = top, .width = width, .height = height};
}

UiRect grown(const UiRect& rect, float by) {
    return box_of(rect.left - by, rect.top - by, rect.width + 2.0F * by, rect.height + 2.0F * by);
}

// A line just outside a positioned box of the parent: `around` is the box's border width.
ViewNode outline_inside(std::string key, float around, float width) {
    const float out = -(around + width);
    return element(std::move(key), "boxline", std::format("left:{0}px;top:{0}px;right:{0}px;bottom:{0}px;", out));
}

// The field's box with its text (the hint while empty), and the caret between the text before and after it.
ViewNode text_field(const ViewInput& input, const std::string& panel, const engine_api::UiTextField& field,
                    const UiRect& rect) {
    const bool focused = input.fields.focused == std::pair(panel, field.id);
    const std::string content = input.fields.text(panel, field.id);
    // Text too long for the box keeps its end, where typing happens, in view.
    const bool long_text = focused && engine_api::ui_text_width(content, engine_api::field_text_size) >
                                          rect.width - 2.0F * engine_api::field_padding;
    ViewNode box = element("field/" + field.id,
                           std::string("field") + (focused ? " focused" : "") + (long_text ? " long" : ""), at(rect));
    const bool caret = focused && input.draw_caret;
    const std::size_t split = caret ? clamp_caret(content, input.caret) : content.size();
    box.children.push_back(text("before", "ftext", "", content.substr(0, split)));
    if (caret) {
        box.children.push_back(element("caret", "caret", ""));
    }
    box.children.push_back(text("after", "ftext", "", content.substr(split)));
    if (content.empty()) {
        box.children.push_back(text("hint", "ftext hint", "", field.placeholder));
    }
    return box;
}

void add_panel(const ViewInput& input, const std::string& id, const PanelLayout& layout, ViewNode& root) {
    const engine_api::UiPanel* panel = input.panels.panel(id);
    if (panel == nullptr) {
        return;
    }
    const UiTheme& theme = input.theme;
    const bool centered = panel->anchor == PanelAnchor::Center;
    ViewNode group = element("panel/" + id, "", "position:absolute;left:0px;top:0px;");
    // Behind a centered menu, so the game's HUD does not show between its buttons.
    if (centered) {
        const UiRect backdrop = grown(layout.bounds, engine_api::panel_gap);
        if (theme.menu.shadow) {
            UiRect shadow = grown(backdrop, std::ceil(shadow_spread + shadow_blur));
            shadow.top += shadow_offset_y;
            group.children.push_back(element("shadow", "menu-shadow", at(shadow)));
        }
        if (theme.menu.outline_width > 0.0F) {
            group.children.push_back(element("outline", "menu-line", at(grown(backdrop, theme.menu.outline_width))));
        }
        group.children.push_back(element("frame", "menu", at(backdrop)));
        if (theme.menu.header && layout.title) {
            const float inset = theme.menu.border_width;
            const float top = backdrop.top + inset;
            UiRect band =
                box_of(backdrop.left + inset, top, backdrop.width - 2.0F * inset,
                       std::max(layout.title->top + layout.title->height + engine_api::panel_gap / 2.0F - top, 0.0F));
            group.children.push_back(element("band", "band", at(band)));
            if (!theme.art.header) {
                band.top += band.height;
                band.height = 1.0F;
                group.children.push_back(element("rule", "rule", at(band)));
            }
        }
    }
    if (panel->title && layout.title) {
        const bool plaque = theme.menu.header.has_value() && !centered;
        const float size = centered ? theme.title_size : theme.corner_title_size;
        ViewNode box = element("title", plaque ? "plaque center" : "center", at(*layout.title));
        box.children.push_back(text("text", "title", std::format("font-size:{}px;", size), input.label(*panel->title)));
        group.children.push_back(std::move(box));
    }
    for (const engine_api::UiSlot& slot : layout.fields) {
        if (const auto field = input.panels.text_field(id, slot.id)) {
            group.children.push_back(text_field(input, id, *field, slot.rect));
        }
    }
    const std::vector<engine_api::UiButtonEntry> entries = input.panels.visible_entries(id);
    for (std::size_t i = 0; i < entries.size() && i < layout.buttons.size(); ++i) {
        ViewNode button = element("button/" + entries[i].id, "btn center", at(layout.buttons[i].rect));
        button.panel = id;
        button.entry = entries[i].id;
        button.children.push_back(text("label", "", "", input.label(entries[i].label)));
        group.children.push_back(std::move(button));
    }
    root.children.push_back(std::move(group));
}

std::string_view justify(HudAnchor anchor) {
    switch (anchor) {
        case HudAnchor::TopLeft:
        case HudAnchor::BottomLeft:
            return "flex-start";
        case HudAnchor::TopRight:
        case HudAnchor::BottomRight:
            return "flex-end";
        default:
            return "center";
    }
}

ViewNode bar(const HudState& state, engine_api::UiVec2 size, const UiTheme& theme, bool in_stack) {
    const auto& look = theme.hud;
    const float width = size.x;
    const float height = size.y;
    // A bar in a stack has no border, edge or round corners: the stack's frame is its border.
    const float border = in_stack ? 0.0F : look.bar_border_width;
    const float inner_radius = in_stack ? 0.0F : std::max(look.bar_radius - border, 0.0F);
    const float inner_width = std::max(width - 2.0F * border, 0.0F);
    const float inner_height = std::max(height - 2.0F * border, 0.0F);
    ViewNode frame = element("hud/" + state.widget.id, in_stack ? "bar" : "bar bar-alone",
                             std::format("width:{}px;height:{}px;", width, height) +
                                 background(state.style.panel.value_or(look.box_background)));
    if (!in_stack && look.box_outline_width > 0.0F) {
        frame.children.push_back(outline_inside("outline", border, look.box_outline_width));
    }
    const float filled = inner_width * state.fill;
    const std::string round = inner_radius > 0.0F ? std::format("border-radius:{}px;", inner_radius) : "";
    const std::string tint = theme.art.bar_fill ? std::format("image-color:{};", css_color(state.style.color)) : "";
    frame.children.push_back(
        element("fill", "barfill",
                at(box_of(0.0F, 0.0F, filled, inner_height)) + background(state.style.color) + round + tint));
    if (look.bar_shine && filled > 0.0F) {
        frame.children.push_back(
            element("shine", "shine", at(box_of(0.0F, 0.0F, filled, std::floor(inner_height / 2.0F))) + round));
    }
    if (!state.text.empty()) {
        frame.children.push_back(text(
            "text", "bartext", std::format("font-size:{}px;", std::clamp(height * 0.8F, 8.0F, 18.0F)), state.text));
    }
    return frame;
}

ViewNode badge(const HudState& state, float size, const UiTheme& theme) {
    ViewNode box = element("hud/" + state.widget.id, "badge", std::format("width:{0}px;height:{0}px;", size));
    const float pad = std::ceil(theme.hud.box_outline_width);
    const float extent = std::ceil(size + 2.0F * pad);
    box.children.push_back(element(
        "diamond", "",
        at(box_of(-pad, -pad, extent, extent)) + std::format("decorator:image({}{});", badge_image_prefix, size)));
    if (!state.text.empty()) {
        box.children.push_back(text(
            "text", "badgetext",
            std::format("font-size:{}px;color:{};", size * theme.hud.badge_text_share, css_color(state.style.color)),
            state.text));
    }
    return box;
}

ViewNode map(const HudState& state, float outer, const UiTheme& theme) {
    const auto& look = theme.hud;
    const float border = look.map_border_width;
    const float size = std::max(outer - 2.0F * border, 0.0F);
    ViewNode wrap = element("hud/" + state.widget.id, "",
                            std::format("position:relative;flex-shrink:0;width:{0}px;height:{0}px;", outer));
    if (look.box_outline_width > 0.0F) {
        const float out = look.box_outline_width;
        wrap.children.push_back(
            element("outline", "boxline", std::format("left:{0}px;top:{0}px;right:{0}px;bottom:{0}px;", -out)));
    }
    ViewNode frame =
        element("frame", "map",
                at(box_of(0.0F, 0.0F, outer, outer)) + background(state.style.panel.value_or(look.box_background)));
    const auto unit = [](float v) { return std::clamp(v, 0.0F, 1.0F); };
    int index = 0;
    for (const engine_api::HudMapRect& wall : state.map.rects) {
        const float left = unit(std::min(wall.min.x, wall.max.x));
        const float top = unit(std::min(wall.min.y, wall.max.y));
        const float right = unit(std::max(wall.min.x, wall.max.x));
        const float bottom = unit(std::max(wall.min.y, wall.max.y));
        frame.children.push_back(element(std::format("rect/{}", index++), "",
                                         at(box_of(left * size, top * size, std::max((right - left) * size, 1.0F),
                                                   std::max((bottom - top) * size, 1.0F))) +
                                             background(wall.color)));
    }
    index = 0;
    for (const engine_api::HudMapMarker& marker : state.map.markers) {
        const bool inside = marker.at.x >= 0.0F && marker.at.x <= 1.0F && marker.at.y >= 0.0F && marker.at.y <= 1.0F;
        if (!inside) {
            continue;
        }
        const float half = marker.size / 2.0F;
        frame.children.push_back(
            element(std::format("marker/{}", index++), "",
                    at(box_of(marker.at.x * size - half, marker.at.y * size - half, marker.size, marker.size)) +
                        background(marker.color)));
    }
    if (theme.art.map) {
        frame.children.push_back(element("art", "mapart", at(box_of(0.0F, 0.0F, size, size))));
    }
    wrap.children.push_back(std::move(frame));
    return wrap;
}

void add_crosshair(const HudState& state, float size, const UiTheme& theme, ViewNode& parent) {
    ViewNode cross =
        element("hud/" + state.widget.id, "", std::format("position:relative;width:{0}px;height:{0}px;", size));
    // A dark edge keeps the cross readable over a bright sky.
    const float edge = std::min(theme.hud.box_outline_width, 1.0F);
    const auto line = [&](const std::string& name, float width, float height) {
        const UiRect rect = box_of((size - width) / 2.0F, (size - height) / 2.0F, width, height);
        if (edge > 0.0F) {
            cross.children.push_back(
                element(name + "-edge", "",
                        at(grown(rect, edge)) +
                            std::format("border-width:{}px;border-color:{};", edge, css_color(theme.hud.box_outline))));
        }
        cross.children.push_back(element(name, "", at(rect) + background(state.style.color)));
    };
    line("across", size, crosshair_thickness);
    line("down", crosshair_thickness, size);
    parent.children.push_back(std::move(cross));
}

void add_block(const ViewInput& input, const HudBlock& block, ViewNode& root) {
    const UiTheme& theme = input.theme;
    const auto& look = theme.hud;
    if (block.lines.empty()) {
        return;
    }
    ViewNode outer = element(
        "hud_block/" + block.lines.front().first, "",
        at(block.rect) + std::format("display:flex;align-items:stretch;justify-content:{};", justify(block.anchor)));
    if (block.stack) {
        ViewNode frame =
            element("stack", "stack", std::format("width:{}px;height:{}px;", block.rect.width, block.rect.height));
        if (look.box_outline_width > 0.0F) {
            frame.children.push_back(outline_inside(
                "outline", std::min(look.bar_border_width, engine_api::hud_stack_inset), look.box_outline_width));
        }
        for (const auto& [id, rect] : block.lines) {
            if (const HudState* state = input.hud.widget(id)) {
                frame.children.push_back(bar(*state, {rect.width, rect.height}, theme, true));
            }
        }
        outer.children.push_back(std::move(frame));
        root.children.push_back(std::move(outer));
        return;
    }
    const bool panel = block.panel.has_value();
    const engine_api::UiVec2 padding = panel ? engine_api::hud_panel_padding : engine_api::UiVec2{};
    ViewNode box =
        element("background", panel ? "hudbg hudpanel" : "hudbg",
                std::format("align-items:{};padding:{}px {}px;", justify(block.anchor), padding.y, padding.x) +
                    (panel ? background(engine_api::hud_panel_fill(*block.panel, look)) : std::string()));
    for (const auto& [id, rect] : block.lines) {
        const HudState* state = input.hud.widget(id);
        if (state == nullptr) {
            continue;
        }
        const HudKind& kind = state->widget.kind;
        switch (kind.type) {
            case HudKind::Type::Text: {
                ViewNode line =
                    element("hud/" + id, "",
                            std::format("display:flex;align-items:center;flex-shrink:0;height:{}px;", rect.height));
                line.children.push_back(
                    text("text", "hudtext",
                         std::format("font-size:{}px;color:{};", kind.font_size, css_color(state->style.color)),
                         state->text));
                box.children.push_back(std::move(line));
                break;
            }
            case HudKind::Type::Bar:
                box.children.push_back(bar(*state, {std::min(kind.size.x, rect.width), kind.size.y}, theme, false));
                break;
            case HudKind::Type::Badge:
                box.children.push_back(badge(*state, kind.size.x, theme));
                break;
            case HudKind::Type::Map:
                box.children.push_back(map(*state, std::min(kind.size.x, rect.width), theme));
                break;
            case HudKind::Type::Crosshair:
                add_crosshair(*state, kind.size.x, theme, box);
                break;
        }
    }
    outer.children.push_back(std::move(box));
    root.children.push_back(std::move(outer));
}

}  // namespace

ViewNode build_view(const ViewInput& input) {
    ViewNode root = element("root", "", "position:absolute;left:0px;top:0px;");
    const auto layouts = input.panels.layouts(input.viewport);
    const auto centered = [&](const std::string& id) {
        const engine_api::UiPanel* panel = input.panels.panel(id);
        return panel != nullptr && panel->anchor == PanelAnchor::Center;
    };
    for (const auto& [id, layout] : layouts) {
        if (!centered(id)) {
            add_panel(input, id, layout, root);
        }
    }
    const engine_api::HudOccupied occupied = engine_api::hud_occupied_by_panels(input.panels, input.viewport);
    for (const HudBlock& block : engine_api::compute_hud_layout(input.hud.widgets(), input.viewport, occupied)) {
        add_block(input, block, root);
    }
    // A centered panel is a menu over the game: it draws above HUD widgets it overlaps.
    for (const auto& [id, layout] : layouts) {
        if (centered(id)) {
            add_panel(input, id, layout, root);
        }
    }
    // Item windows stay above everything.
    add_grids(input, root);
    if (input.art_loading) {
        // Opaque: nothing undrawn shows through, and nothing under it can be clicked.
        ViewNode screen =
            element("art_loading_screen", "center",
                    at(box_of(0.0F, 0.0F, input.viewport.x, input.viewport.y)) + background(input.theme.loading.fill));
        screen.children.push_back(text(
            "text", "title",
            std::format("font-size:{}px;color:{};", input.theme.loading.text_size, css_color(input.theme.loading.text)),
            "Loading\u2026"));
        root.children.push_back(std::move(screen));
    }
    return root;
}

}  // namespace retreat::engine_ui
