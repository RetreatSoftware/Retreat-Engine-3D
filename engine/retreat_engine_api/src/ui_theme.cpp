#include "retreat_engine_api/ui_theme.hpp"

#include <algorithm>
#include <cmath>

#include "retreat_engine_api/float_text.hpp"

namespace retreat::engine_api {

namespace {

[[nodiscard]] bool ends_with_ignoring_case(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) {
        return false;
    }
    return std::ranges::equal(text.substr(text.size() - suffix.size()), suffix, [](char left, char right) {
        return (left >= 'A' && left <= 'Z' ? static_cast<char>(left - 'A' + 'a') : left) == right;
    });
}

void add_once(std::vector<std::string>& paths, const std::string& path) {
    if (!path.empty() && std::ranges::find(paths, path) == paths.end()) {
        paths.push_back(path);
    }
}

}  // namespace

std::array<std::pair<std::string_view, const std::optional<UiFrameArt>*>, 14> UiArt::parts() const {
    return {{{"menu", &menu},
             {"header", &header},
             {"window", &window},
             {"tooltip", &tooltip},
             {"button", &button},
             {"button_hovered", &button_hovered},
             {"button_pressed", &button_pressed},
             {"cell", &cell},
             {"slot", &slot},
             {"hud_panel", &hud_panel},
             {"stack", &stack},
             {"bar_fill", &bar_fill},
             {"badge", &badge},
             {"map", &map}}};
}

std::vector<std::string> UiArt::image_paths() const {
    std::vector<std::string> paths;
    for (const auto& [name, art] : parts()) {
        if (art->has_value()) {
            add_once(paths, (*art)->image);
        }
    }
    return paths;
}

std::vector<std::string> UiArt::problems() const {
    std::vector<std::string> problems;
    for (const auto& [name, art] : parts()) {
        if (!art->has_value()) {
            continue;
        }
        const UiFrameArt& frame = **art;
        if (!ends_with_ignoring_case(frame.image, ".png") || frame.image.find("..") != std::string::npos) {
            problems.push_back("UiTheme::art." + std::string(name) + " image `" + frame.image +
                               "` must be a .png path inside the assets folder (e.g. `ui/window.png`)");
        }
        if (!(std::isfinite(frame.slice) && frame.slice >= 0.0F)) {
            problems.push_back("UiTheme::art." + std::string(name) + " slice must be 0 or more, got " +
                               float_text(frame.slice));
        }
    }
    return problems;
}

std::vector<std::string> UiTheme::font_paths() const {
    std::vector<std::string> paths;
    add_once(paths, title_font);
    add_once(paths, body_font);
    return paths;
}

std::vector<std::string> UiTheme::problems() const {
    std::vector<std::string> problems;
    const std::array<std::pair<std::string_view, const std::string*>, 2> fonts{
        {{"title_font", &title_font}, {"body_font", &body_font}}};
    for (const auto& [field_name, path] : fonts) {
        if (path->empty()) {
            continue;
        }
        if (!(ends_with_ignoring_case(*path, ".ttf") || ends_with_ignoring_case(*path, ".otf")) ||
            path->find("..") != std::string::npos) {
            problems.push_back("UiTheme::" + std::string(field_name) + " `" + *path +
                               "` must be a .ttf or .otf path inside the assets folder (e.g. `fonts/Body.ttf`)");
        }
    }
    if (!(title_weight >= 100.0F && title_weight <= 900.0F)) {
        problems.push_back("UiTheme::title_weight must be 100 to 900, got " + float_text(title_weight));
    }
    const std::array<std::pair<std::string_view, float>, 4> sizes{{{"title_size", title_size},
                                                                   {"corner_title_size", corner_title_size},
                                                                   {"button.text_size", button.text_size},
                                                                   {"loading.text_size", loading.text_size}}};
    for (const auto& [field_name, size] : sizes) {
        if (!(std::isfinite(size) && size > 0.0F)) {
            problems.push_back("UiTheme::" + std::string(field_name) + " must be more than 0, got " + float_text(size));
        }
    }
    if (!(hud.badge_text_share > 0.0F && hud.badge_text_share <= 1.0F)) {
        problems.push_back("UiTheme::hud.badge_text_share must be more than 0 and at most 1, got " +
                           float_text(hud.badge_text_share));
    }
    if (!(grid.item_fill_alpha >= 0.0F && grid.item_fill_alpha <= 1.0F)) {
        problems.push_back("UiTheme::grid.item_fill_alpha must be 0 to 1, got " + float_text(grid.item_fill_alpha));
    }
    for (std::string& problem : art.problems()) {
        problems.push_back(std::move(problem));
    }
    return problems;
}

SrgbColor hud_panel_fill(SrgbColor panel, const UiHudLook& hud) {
    if (!hud.panel_tint) {
        return panel;
    }
    return hud.panel_tint->with_alpha(std::max(panel.a, hud.panel_min_alpha));
}

std::pair<SrgbColor, SrgbColor> item_tile_colors(SrgbColor item, const UiGridLook& grid, float alpha) {
    const float opacity = item.a * alpha;
    return {item.with_alpha(opacity * grid.item_fill_alpha),
            grid.item_border_width > 0.0F ? item.with_alpha(opacity) : SrgbColor::none()};
}

SrgbColor tooltip_border(std::optional<SrgbColor> first_line, const UiTheme& theme) {
    return first_line && theme.grid.tooltip_border_from_title ? *first_line : theme.tooltip.border;
}

}  // namespace retreat::engine_api
