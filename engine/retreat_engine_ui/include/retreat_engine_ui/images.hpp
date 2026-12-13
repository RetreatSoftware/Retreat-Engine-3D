// Pure pixel work of the UI: the one place a color leaves sRGB-with-alpha for what the renderer blends, the gradient
// strip, and the images the engine makes because RmlUi cannot draw them itself (a box shadow, the badge's diamond).
#pragma once

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "retreat_engine_api/ui_color.hpp"

namespace retreat::engine_ui {

// RGBA8 rows, top row first, straight (not premultiplied) alpha unless a function says otherwise.
struct UiImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
};

// What an sRGB texture must hold so that sampling gives premultiplied linear light: encode(linear(c) * a), a.
void to_texture_bytes(std::span<std::uint8_t> straight_rgba);
// The same from RmlUi's bytes, which are premultiplied in sRGB.
void premultiplied_to_texture_bytes(std::span<std::uint8_t> premultiplied_rgba);

// A gradient stop: place 0 to 1 and straight color.
using GradientStop = std::pair<float, engine_api::SrgbColor>;
// `texels` colors from the first stop to the last, mixed in Oklab (what the Rust build's gradients did).
[[nodiscard]] UiImage gradient_strip(std::span<const GradientStop> stops, std::uint32_t texels);

// The shadow of a rounded box, as a 9-slice image: draw it `margin` pixels beyond the box on every side, its corners
// `slice` pixels wide. `margin` is spread + blur.
struct ShadowImage {
    UiImage image;
    float margin = 0.0F;
    float slice = 0.0F;
};
[[nodiscard]] ShadowImage box_shadow_image(engine_api::SrgbColor color, float radius, float blur, float spread);

// The badge: a square of side size/sqrt(2) turned 45 degrees (its corners on the box's edges), with its border, an
// outline outside it and, when given, its art turned with it. The image is `size + 2 * ceil(outline_width)` wide.
struct DiamondLook {
    engine_api::SrgbColor fill;
    engine_api::SrgbColor border;
    float border_width = 0.0F;
    engine_api::SrgbColor outline;
    float outline_width = 0.0F;
};
[[nodiscard]] UiImage diamond_image(float size, const DiamondLook& look, const UiImage* art, float art_slice);

}  // namespace retreat::engine_ui
