// A color as modules and themes give it: sRGB components 0-1 with straight (not premultiplied) alpha. The contract
// never converts it to linear light; the engine's UI renderer does that in one place.
#pragma once

#include <cstdint>

namespace retreat::engine_api {

struct SrgbColor {
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 1.0F;

    constexpr SrgbColor() = default;
    constexpr SrgbColor(float red, float green, float blue, float alpha = 1.0F) : r(red), g(green), b(blue), a(alpha) {}

    [[nodiscard]] static constexpr SrgbColor bytes(std::uint32_t red, std::uint32_t green, std::uint32_t blue) {
        return {static_cast<float>(red) / 255.0F, static_cast<float>(green) / 255.0F, static_cast<float>(blue) / 255.0F,
                1.0F};
    }
    [[nodiscard]] static constexpr SrgbColor white() {
        return {1.0F, 1.0F, 1.0F, 1.0F};
    }
    [[nodiscard]] static constexpr SrgbColor none() {
        return {0.0F, 0.0F, 0.0F, 0.0F};
    }
    [[nodiscard]] constexpr SrgbColor with_alpha(float alpha) const {
        return {r, g, b, alpha};
    }
    [[nodiscard]] constexpr bool operator==(const SrgbColor&) const = default;
};

}  // namespace retreat::engine_api
