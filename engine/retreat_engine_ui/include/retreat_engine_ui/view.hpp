// What the UI shows, as plain data: a tree of elements built from the model (panels, HUD, theme, view size) by pure
// functions, which the runtime diffs onto RmlUi's document. Looks that depend only on the theme are stylesheet
// classes (stylesheet()); positions and module colors are inline styles.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/ui_grid.hpp"
#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_api/ui_theme.hpp"

namespace retreat::engine_ui {

struct ViewNode {
    std::string key;  // unique among its siblings; an element keeps its identity (hover, press) across frames
    std::string classes;
    std::string style;
    std::string text;  // a text element (no children)
    // A button: clicking it presses this entry.
    std::string panel;
    std::string entry;
    std::vector<ViewNode> children;

    [[nodiscard]] bool operator==(const ViewNode&) const = default;
};

// The image sizes a stylesheet needs, by asset path (width, height).
using ImageSizes = std::map<std::string, std::pair<std::uint32_t, std::uint32_t>>;

struct ViewInput {
    const engine_api::UiPanels& panels;
    const engine_api::UiHud& hud;
    const engine_api::UiTheme& theme;
    const engine_api::UiTextFields& fields;
    std::size_t caret = 0;  // of the focused field, in bytes
    bool draw_caret = true;
    const engine_api::UiGrids& grids;
    const engine_api::GridLayout& grid_layout;
    std::optional<engine_api::UiVec2> pointer;        // a dragged item over no window follows it
    const std::set<std::string, std::less<>>& icons;  // the item images that are on screen
    engine_api::UiVec2 viewport;
    // Fills the {key:<action>} placeholders of a title or label.
    std::function<std::string(const std::string&)> label;
    // The art of the player's place is loading: the loading screen covers everything.
    bool art_loading = false;
};

[[nodiscard]] ViewNode build_view(const ViewInput& input);

// The font family names the runtime registered for the theme's two fonts.
struct FontFamilies {
    std::string title;
    std::string body;
};

// The theme as a stylesheet. `images` holds the size of every art image the theme names.
[[nodiscard]] std::string stylesheet(const engine_api::UiTheme& theme, const ImageSizes& images,
                                     const FontFamilies& fonts);

// `#rrggbbaa`.
[[nodiscard]] std::string css_color(const engine_api::SrgbColor& color);

// The built-in font's family.
inline constexpr std::string_view default_font_family = "ui-default";

// The names of the images the engine makes (view and runtime agree on them here).
inline constexpr std::string_view shadow_image_name = "gen/shadow";
inline constexpr std::string_view window_shadow_image_name = "gen/window_shadow";
inline constexpr std::string_view badge_image_prefix = "gen/badge-";
inline constexpr std::string_view asset_image_prefix = "asset/";

// The box shadow of a theme frame, as the Rust build drew it.
inline constexpr float shadow_offset_y = 3.0F;
inline constexpr float shadow_spread = 1.0F;
inline constexpr float shadow_blur = 6.0F;

}  // namespace retreat::engine_ui
