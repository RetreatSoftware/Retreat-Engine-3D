// How every UI the engine draws looks: fonts, colors, frames and frame art (port of retreat_engine_api/src/ui_theme.rs
// and ui_art.rs). A game inserts its own UiTheme resource; without one the engine draws UiTheme{}, the look from before
// themes. A theme never decides where things go (ui_panel.hpp, ui_hud.hpp) or the colors a module gives its content.
//
// Fonts and images are paths inside the game's assets folder; an empty path means the built-in font or no art.
// Snapshots wait until a theme's files are loaded. Defaults are exactly the Rust build's: keep them so.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/ui_color.hpp"

namespace retreat::engine_api {

// One 9-slice image over a frame's fill and under its content: corners keep their size, sides stretch. `slice` 0
// stretches the whole image. An image must not be bigger than the smallest node it frames.
struct UiFrameArt {
    std::string image;  // a .png path inside the assets folder
    float slice = 0.0F;
    UiFrameArt() = default;
    UiFrameArt(std::string image_path, float slice_pixels) : image(std::move(image_path)), slice(slice_pixels) {}
    [[nodiscard]] bool operator==(const UiFrameArt&) const = default;
};

// Which parts a theme draws art on (nullopt: the theme's colors only). Text fields have none.
struct UiArt {
    std::optional<UiFrameArt> menu;     // behind a centered menu
    std::optional<UiFrameArt> header;   // its title band, and a corner title's plaque
    std::optional<UiFrameArt> window;   // item windows (U2)
    std::optional<UiFrameArt> tooltip;  // item tooltips (U2); keep its outer pixel transparent
    std::optional<UiFrameArt> button;   // a missing hovered or pressed image keeps the normal one
    std::optional<UiFrameArt> button_hovered;
    std::optional<UiFrameArt> button_pressed;
    std::optional<UiFrameArt> cell;       // each cell of a cells window (U2)
    std::optional<UiFrameArt> slot;       // each slot of a slots window (U2)
    std::optional<UiFrameArt> hud_panel;  // HUD text panels
    std::optional<UiFrameArt> stack;      // the frame around a stack of bars
    std::optional<UiFrameArt> bar_fill;   // over a bar's filled part, multiplied by its color
    std::optional<UiFrameArt> badge;      // the badge's square, turned 45 degrees with it
    std::optional<UiFrameArt> map;        // over a map, above its contents
    [[nodiscard]] bool operator==(const UiArt&) const = default;

    // Every part with its name (for messages) and art.
    [[nodiscard]] std::array<std::pair<std::string_view, const std::optional<UiFrameArt>*>, 14> parts() const;
    // The image paths to load, in part order, without repeats.
    [[nodiscard]] std::vector<std::string> image_paths() const;
    [[nodiscard]] std::vector<std::string> problems() const;
};

// A box behind content: flat or top-to-bottom gradient fill, border, outline outside it, rounded corners, shadow.
struct UiFrameLook {
    SrgbColor fill;
    std::optional<SrgbColor> fill_bottom;
    SrgbColor border = SrgbColor::none();
    float border_width = 0.0F;  // inside the box
    SrgbColor outline = SrgbColor::none();
    float outline_width = 0.0F;  // outside the border
    float radius = 0.0F;
    std::optional<SrgbColor> shadow;
    std::optional<SrgbColor> header;  // a band behind a title

    [[nodiscard]] static UiFrameLook flat(SrgbColor color) {
        UiFrameLook look;
        look.fill = color;
        return look;
    }
    [[nodiscard]] bool operator==(const UiFrameLook&) const = default;
};

struct UiButtonLook {
    SrgbColor fill{0.16F, 0.17F, 0.20F};
    SrgbColor hovered{0.25F, 0.27F, 0.32F};
    SrgbColor pressed{0.35F, 0.45F, 0.65F};
    std::optional<SrgbColor> fill_bottom;  // gradient on the normal state only
    SrgbColor border = SrgbColor::none();
    SrgbColor border_hovered = SrgbColor::none();  // while hovered or pressed
    float border_width = 0.0F;
    float radius = 0.0F;
    SrgbColor text = SrgbColor::white();
    float text_size = 16.0F;
    bool title_font = false;  // labels in the title font
    [[nodiscard]] bool operator==(const UiButtonLook&) const = default;
};

struct UiFieldLook {
    SrgbColor fill{0.08F, 0.09F, 0.11F};
    SrgbColor focused{0.12F, 0.14F, 0.20F};
    SrgbColor border = SrgbColor::none();
    SrgbColor focused_border = SrgbColor::none();
    float border_width = 0.0F;
    float radius = 0.0F;
    SrgbColor text = SrgbColor::white();
    SrgbColor placeholder{0.55F, 0.57F, 0.62F};
    [[nodiscard]] bool operator==(const UiFieldLook&) const = default;
};

struct UiGridLook {
    SrgbColor cell{0.17F, 0.18F, 0.21F};
    SrgbColor line{0.34F, 0.36F, 0.41F};  // between cells
    SrgbColor slot{0.20F, 0.21F, 0.25F};
    SrgbColor slot_border = SrgbColor::none();
    float slot_border_width = 0.0F;
    SrgbColor slot_label{0.55F, 0.56F, 0.60F};
    SrgbColor footer{0.95F, 0.85F, 0.45F};
    SrgbColor scroll_track{0.14F, 0.15F, 0.17F};
    SrgbColor scroll_thumb{0.45F, 0.47F, 0.52F};
    float item_fill_alpha = 1.0F;
    float item_border_width = 0.0F;
    bool tooltip_border_from_title = false;
    [[nodiscard]] bool operator==(const UiGridLook&) const = default;
};

struct UiHudLook {
    std::optional<SrgbColor> panel_tint;  // replaces the hue of modules' HUD panels
    float panel_min_alpha = 0.0F;         // least opacity of a tinted panel
    SrgbColor panel_border = SrgbColor::none();
    float panel_border_width = 0.0F;
    float panel_radius = 0.0F;
    SrgbColor box_background{0.05F, 0.05F, 0.08F, 0.7F};  // behind a bar or map without a panel color
    SrgbColor bar_border = SrgbColor::none();
    float bar_border_width = 0.0F;
    float bar_radius = 0.0F;
    std::optional<SrgbColor> bar_shine;  // a lighter band over the top half of a fill
    SrgbColor bar_text = SrgbColor::white();
    SrgbColor map_border = SrgbColor::none();
    float map_border_width = 0.0F;
    SrgbColor box_outline = SrgbColor::none();
    float box_outline_width = 0.0F;
    SrgbColor badge_fill{0.05F, 0.05F, 0.08F, 0.85F};
    SrgbColor badge_border{0.6F, 0.6F, 0.65F};
    float badge_border_width = 2.0F;
    float badge_text_share = 0.42F;  // text size per badge size
    [[nodiscard]] bool operator==(const UiHudLook&) const = default;
};

struct UiLoadingLook {
    SrgbColor fill{0.05F, 0.05F, 0.07F};
    SrgbColor text = SrgbColor::white();
    float text_size = 28.0F;
    [[nodiscard]] bool operator==(const UiLoadingLook&) const = default;
};

// The look of every UI the engine draws (a resource).
struct UiTheme {
    std::string title_font;  // asset path of titles; empty: the built-in font
    std::string body_font;   // everything else
    float title_weight = 400.0F;
    SrgbColor title_color = SrgbColor::white();
    float title_size = 20.0F;         // centered menu titles
    float corner_title_size = 20.0F;  // titles of panels at a top corner
    SrgbColor text_color = SrgbColor::white();
    std::optional<SrgbColor> text_shadow;  // 1 px under text drawn over the world
    UiFrameLook menu = UiFrameLook::flat({0.07F, 0.08F, 0.10F});
    UiFrameLook window = UiFrameLook::flat({0.08F, 0.09F, 0.11F, 0.92F});
    UiFrameLook tooltip = UiFrameLook::flat({0.03F, 0.03F, 0.04F, 0.95F});
    UiButtonLook button;
    UiFieldLook field;
    UiGridLook grid;
    UiHudLook hud;
    UiLoadingLook loading;
    UiArt art;
    [[nodiscard]] bool operator==(const UiTheme&) const = default;

    // The font paths it loads (title first), without repeats.
    [[nodiscard]] std::vector<std::string> font_paths() const;
    // Mistakes that would draw a broken UI, each naming the field. Empty when valid.
    [[nodiscard]] std::vector<std::string> problems() const;
};

// The color a HUD panel is drawn in: `panel`, or with a theme tint the tint at the module's opacity (at least
// panel_min_alpha).
[[nodiscard]] SrgbColor hud_panel_fill(SrgbColor panel, const UiHudLook& hud);
// (fill, border) of an item's cells from its own color; `alpha` fades a dragged item.
[[nodiscard]] std::pair<SrgbColor, SrgbColor> item_tile_colors(SrgbColor item, const UiGridLook& grid, float alpha);
// The tooltip's border: the first line's color when the theme says so, else the tooltip frame's border.
[[nodiscard]] SrgbColor tooltip_border(std::optional<SrgbColor> first_line, const UiTheme& theme);

}  // namespace retreat::engine_api
