// The pieces view.cpp and grid_view.cpp build elements with.
#pragma once

#include <format>
#include <string>
#include <utility>

#include "retreat_engine_ui/view.hpp"

namespace retreat::engine_ui::parts {

inline std::string at(const engine_api::UiRect& rect) {
    return std::format("position:absolute;left:{}px;top:{}px;width:{}px;height:{}px;", rect.left, rect.top, rect.width,
                       rect.height);
}

inline std::string background(const engine_api::SrgbColor& color) {
    return std::format("background-color:{};", css_color(color));
}

inline ViewNode element(std::string key, std::string classes, std::string style) {
    ViewNode node;
    node.key = std::move(key);
    node.classes = std::move(classes);
    node.style = std::move(style);
    return node;
}

inline ViewNode text(std::string key, std::string classes, std::string style, std::string content) {
    ViewNode span = element(std::move(key), std::move(classes), std::move(style));
    span.text = std::move(content);
    return span;
}

}  // namespace retreat::engine_ui::parts
