// The theme as RCSS. Positions never come from here (view.cpp computes them); this is only the look.
#include <algorithm>
#include <cmath>
#include <format>

#include "retreat_engine_ui/images.hpp"
#include "retreat_engine_ui/view.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::SrgbColor;
using engine_api::UiFrameArt;
using engine_api::UiTheme;

int byte_of(float value) {
    return static_cast<int>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

std::string border(float width, const SrgbColor& color, float radius) {
    std::string css;
    if (width > 0.0F) {
        css += std::format("border-width:{}px;border-color:{};", width, css_color(color));
    }
    if (radius > 0.0F) {
        css += std::format("border-radius:{}px;", radius);
    }
    return css;
}

class Sheet {
public:
    explicit Sheet(const ImageSizes& images) : images_(images) {}

    // The decorator function drawing `art`, registering its spritesheet; empty without art.
    std::string art(const std::string& name, const std::optional<UiFrameArt>& art) {
        if (!art) {
            return {};
        }
        const auto size = images_.find(art->image);
        if (size == images_.end()) {
            return {};
        }
        const auto [width, height] = size->second;
        const float s = art->slice;
        sheets_ += std::format("@spritesheet sheet-{0}{{src:{1}{2};{0}:0px 0px {3}px {4}px;", name, asset_image_prefix,
                               art->image, width, height);
        if (s > 0.0F) {
            sheets_ += std::format("{}-inner:{}px {}px {}px {}px;}}", name, s, s, static_cast<float>(width) - 2.0F * s,
                                   static_cast<float>(height) - 2.0F * s);
            return std::format("ninepatch({0}, {0}-inner)", name);
        }
        sheets_ += "}";
        return std::format("image({})", name);
    }

    static std::string gradient(const SrgbColor& top, const SrgbColor& bottom) {
        return std::format("linear-gradient(to bottom, {}, {}) padding-box", css_color(top), css_color(bottom));
    }

    // fill (flat or gradient) with art over it. Art covers the content box, inside border and padding, as the Rust
    // build's image nodes did.
    static std::string fill(const SrgbColor& top, const std::optional<SrgbColor>& bottom, const std::string& art) {
        std::string decorators = art.empty() ? std::string() : art + " content-box";
        if (bottom) {
            decorators += (decorators.empty() ? "" : ", ") + gradient(top, *bottom);
        }
        std::string css =
            bottom ? std::string("background-color:#00000000;") : std::format("background-color:{};", css_color(top));
        css += std::format("decorator:{};", decorators.empty() ? std::string("none") : decorators);
        return css;
    }

    void rule(std::string_view selector, const std::string& body) {
        rules_ += std::format("{}{{{}}}", selector, body);
    }

    // The nine-patch of a frame's baked shadow; `name` is its image (runtime.cpp bakes it).
    std::string shadow(const std::optional<SrgbColor>& color, float radius, std::string_view name,
                       std::string_view image) {
        if (!color) {
            return {};
        }
        const ShadowImage shadow = box_shadow_image(*color, radius, shadow_blur, shadow_spread);
        const float s = shadow.slice;
        const auto side = static_cast<float>(shadow.image.width);
        sheets_ +=
            std::format("@spritesheet sheet-{0}{{src:{1};{0}:0px 0px {2}px {2}px;{0}-inner:{3}px {3}px {4}px {4}px;}}",
                        name, image, side, s, side - 2.0F * s);
        return std::format("decorator:ninepatch({0}, {0}-inner);", name);
    }

    [[nodiscard]] std::string text() const {
        return sheets_ + rules_;
    }

private:
    const ImageSizes& images_;
    std::string sheets_;
    std::string rules_;
};

}  // namespace

std::string css_color(const SrgbColor& color) {
    return std::format("#{:02x}{:02x}{:02x}{:02x}", byte_of(color.r), byte_of(color.g), byte_of(color.b),
                       byte_of(color.a));
}

std::string stylesheet(const UiTheme& theme, const ImageSizes& images, const FontFamilies& fonts) {
    Sheet sheet(images);
    const int title_weight = theme.title_font.empty() ? 400 : static_cast<int>(std::lround(theme.title_weight));
    const std::string title_text = std::format("font-family:{};font-weight:{};", fonts.title, title_weight);
    const std::string shadow_text = theme.text_shadow
                                        ? std::format("font-effect:shadow(1px 1px {});", css_color(*theme.text_shadow))
                                        : std::string();

    // RmlUi has no default styles.
    sheet.rule("*", "box-sizing:border-box;");
    sheet.rule("body", std::format("display:block;position:absolute;left:0px;top:0px;width:100%;height:100%;"
                                   "pointer-events:none;font-family:{};font-weight:400;font-size:16px;"
                                   "line-height:1.2;color:{};",
                                   fonts.body, css_color(theme.text_color)));
    sheet.rule("div", "display:block;");
    // `pre`: runs of spaces and line breaks stay, as in the Rust build (text columns are made of spaces).
    sheet.rule("span", "display:block;position:relative;white-space:pre;flex-shrink:0;");
    sheet.rule(".center", "display:flex;justify-content:center;align-items:center;");

    // The centered menu and titles.
    const auto& menu = theme.menu;
    sheet.rule(".menu", Sheet::fill(menu.fill, menu.fill_bottom, sheet.art("art-menu", theme.art.menu)) +
                            border(menu.border_width, menu.border, menu.radius));
    sheet.rule(".menu-line", border(menu.outline_width, menu.outline, menu.radius + menu.outline_width));
    sheet.rule(".menu-shadow", sheet.shadow(menu.shadow, menu.radius, "shadow", shadow_image_name));
    const std::string header = sheet.art("art-header", theme.art.header);
    if (menu.header) {
        sheet.rule(".band", Sheet::fill(*menu.header, std::nullopt, header));
        sheet.rule(".plaque", Sheet::fill(*menu.header, std::nullopt, header) + border(1.0F, menu.border, menu.radius));
    }
    sheet.rule(".rule", std::format("background-color:{};", css_color(menu.border)));
    sheet.rule(".title", title_text + shadow_text + std::format("color:{};", css_color(theme.title_color)) +
                             (menu.header ? "white-space:nowrap;" : "white-space:normal;text-align:center;"));

    // Buttons: their art and colors change with the state.
    const auto& button = theme.button;
    const std::string normal = sheet.art("art-button", theme.art.button);
    const std::string hovered = theme.art.button_hovered ? sheet.art("art-hover", theme.art.button_hovered) : normal;
    const std::string pressed = theme.art.button_pressed ? sheet.art("art-press", theme.art.button_pressed) : normal;
    sheet.rule(".btn", "pointer-events:auto;" + Sheet::fill(button.fill, button.fill_bottom, normal) +
                           border(button.border_width, button.border, button.radius) +
                           std::format("color:{};font-size:{}px;", css_color(button.text), button.text_size) +
                           (button.title_font ? title_text : std::string()));
    const std::string edge =
        button.border_width > 0.0F ? std::format("border-color:{};", css_color(button.border_hovered)) : "";
    sheet.rule(".btn:hover", Sheet::fill(button.hovered, std::nullopt, hovered) + edge);
    sheet.rule(".btn:active", Sheet::fill(button.pressed, std::nullopt, pressed) + edge);

    // Text fields.
    const auto& field = theme.field;
    sheet.rule(".field", std::format("display:flex;align-items:center;overflow:hidden;padding:0px {}px;"
                                     "background-color:{};color:{};font-size:{}px;",
                                     engine_api::field_padding, css_color(field.fill), css_color(field.text),
                                     engine_api::field_text_size) +
                             border(field.border_width, field.border, field.radius));
    sheet.rule(".focused",
               std::format("background-color:{};", css_color(field.focused)) +
                   (field.border_width > 0.0F ? std::format("border-color:{};", css_color(field.focused_border))
                                              : std::string()));
    sheet.rule(".long", "justify-content:flex-end;");
    sheet.rule(".ftext", "white-space:pre;flex-shrink:0;");
    sheet.rule(".hint", std::format("color:{};", css_color(field.placeholder)));
    sheet.rule(".caret", std::format("width:1px;height:{}px;flex-shrink:0;background-color:{};",
                                     engine_api::field_text_size + 2.0F, css_color(field.text)));

    // Item windows and their tooltip.
    const auto& window = theme.window;
    sheet.rule(".gwindow", Sheet::fill(window.fill, window.fill_bottom, sheet.art("art-window", theme.art.window)) +
                               border(window.border_width, window.border, window.radius));
    sheet.rule(".gwindow-line", border(window.outline_width, window.outline, window.radius + window.outline_width));
    sheet.rule(".gwindow-shadow", sheet.shadow(window.shadow, window.radius, "wshadow", window_shadow_image_name));
    if (window.header) {
        sheet.rule(".gband", Sheet::fill(*window.header, std::nullopt, {}));
    }
    sheet.rule(".gtitlebox", "display:flex;align-items:center;");
    sheet.rule(".gtitle", title_text + std::format("font-size:{}px;color:{};", engine_api::grid_title_text_size,
                                                   css_color(theme.title_color)));
    sheet.rule(".gfooter", std::format("font-size:{}px;color:{};", engine_api::grid_footer_text_size,
                                       css_color(theme.grid.footer)));
    sheet.rule(".gcells", "overflow:hidden;");
    const std::string cell_art = sheet.art("art-cell", theme.art.cell);
    sheet.rule(".gcell", cell_art.empty() ? std::string() : "decorator:" + cell_art + " content-box;");
    const std::string slot_art = sheet.art("art-slot", theme.art.slot);
    sheet.rule(".gslot", (slot_art.empty() ? std::string() : "decorator:" + slot_art + " content-box;"));
    sheet.rule(".gslotlabel", "font-size:13px;");
    sheet.rule(".gitem", "");
    sheet.rule(".glabel", "position:absolute;left:3px;bottom:1px;font-size:13px;");
    const auto& tip = theme.tooltip;
    sheet.rule(".gtooltip", Sheet::fill(tip.fill, tip.fill_bottom, sheet.art("art-tooltip", theme.art.tooltip)) +
                                border(tip.border_width, tip.border, tip.radius));
    sheet.rule(".gtiptitle", title_text + "font-size:15px;");
    sheet.rule(".gtipline", "font-size:15px;");

    // HUD.
    const auto& hud = theme.hud;
    const std::string panel_art = sheet.art("art-hudpanel", theme.art.hud_panel);
    sheet.rule(".hudbg", "display:flex;flex-direction:column;flex-shrink:0;");
    sheet.rule(".hudpanel", border(hud.panel_border_width, hud.panel_border, hud.panel_radius) +
                                (panel_art.empty() ? std::string() : "decorator:" + panel_art + " content-box;"));
    sheet.rule(".hudtext", shadow_text);
    sheet.rule(".boxline", border(hud.box_outline_width, hud.box_outline, 0.0F) + "position:absolute;");
    sheet.rule(".bar", "display:flex;justify-content:center;align-items:center;flex-shrink:0;position:relative;");
    sheet.rule(".bar-alone", border(hud.bar_border_width, hud.bar_border, hud.bar_radius));
    sheet.rule(".shine", hud.bar_shine ? std::format("background-color:{};", css_color(*hud.bar_shine)) : "");
    sheet.rule(".bartext", shadow_text + std::format("color:{};", css_color(hud.bar_text)));
    const std::string fill_art = sheet.art("art-barfill", theme.art.bar_fill);
    sheet.rule(".barfill", fill_art.empty() ? std::string() : "decorator:" + fill_art + ";");
    const std::string stack_art = sheet.art("art-stack", theme.art.stack);
    const float stack_border = std::min(hud.bar_border_width, engine_api::hud_stack_inset);
    sheet.rule(".stack", std::format("display:flex;flex-direction:column;flex-shrink:0;position:relative;row-gap:{}px;"
                                     "padding:{}px;background-color:{};",
                                     engine_api::hud_stack_gap, engine_api::hud_stack_inset - stack_border,
                                     css_color(hud.box_background)) +
                             border(stack_border, hud.bar_border, hud.bar_radius) +
                             (stack_art.empty() ? std::string() : "decorator:" + stack_art + " content-box;"));
    sheet.rule(".badge", "display:flex;justify-content:center;align-items:center;flex-shrink:0;position:relative;");
    sheet.rule(".badgetext", title_text + shadow_text);
    sheet.rule(".map", "display:block;position:relative;overflow:hidden;flex-shrink:0;" +
                           border(hud.map_border_width, hud.map_border, 0.0F));
    const std::string map_art = sheet.art("art-map", theme.art.map);
    sheet.rule(".mapart", map_art.empty() ? std::string() : "decorator:" + map_art + ";");
    return sheet.text();
}

}  // namespace retreat::engine_ui
