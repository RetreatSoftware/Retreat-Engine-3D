#include "retreat_engine_ui/images.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace retreat::engine_ui {
namespace {

using engine_api::SrgbColor;

float linear_of(float c) {
    return c <= 0.04045F ? c / 12.92F : std::pow((c + 0.055F) / 1.055F, 2.4F);
}

float srgb_of(float c) {
    return c <= 0.0031308F ? c * 12.92F : 1.055F * std::pow(c, 1.0F / 2.4F) - 0.055F;
}

std::uint8_t byte_of(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

struct Lab {
    Lab(float lightness, float green_red, float blue_yellow) : l(lightness), a(green_red), b(blue_yellow) {}
    float l;
    float a;
    float b;
};

Lab oklab_of(const SrgbColor& color) {
    const float r = linear_of(color.r);
    const float g = linear_of(color.g);
    const float b = linear_of(color.b);
    const float l = std::cbrt(0.4122214708F * r + 0.5363325363F * g + 0.0514459929F * b);
    const float m = std::cbrt(0.2119034982F * r + 0.6806995451F * g + 0.1073969566F * b);
    const float s = std::cbrt(0.0883024619F * r + 0.2817188376F * g + 0.6299787005F * b);
    return {0.2104542553F * l + 0.7936177850F * m - 0.0040720468F * s,
            1.9779984951F * l - 2.4285922050F * m + 0.4505937099F * s,
            0.0259040371F * l + 0.7827717662F * m - 0.8086757660F * s};
}

SrgbColor srgb_from(const Lab& lab, float alpha) {
    const auto cube = [](float v) { return v * v * v; };
    const float l = cube(lab.l + 0.3963377774F * lab.a + 0.2158037573F * lab.b);
    const float m = cube(lab.l - 0.1055613458F * lab.a - 0.0638541728F * lab.b);
    const float s = cube(lab.l - 0.0894841775F * lab.a - 1.2914855480F * lab.b);
    const auto channel = [](float v) { return srgb_of(std::max(v, 0.0F)); };
    return {channel(4.0767416621F * l - 3.3077115913F * m + 0.2309699292F * s),
            channel(-1.2684380046F * l + 2.6097574011F * m - 0.3413193965F * s),
            channel(-0.0041960863F * l - 0.7034186147F * m + 1.7076147010F * s), alpha};
}

// Straight `over` on top of straight `under`, in sRGB (only used to build generated images).
SrgbColor over(const SrgbColor& top, const SrgbColor& under) {
    const float alpha = top.a + under.a * (1.0F - top.a);
    if (alpha <= 0.0F) {
        return SrgbColor::none();
    }
    const auto mix = [&](float t, float u) { return (t * top.a + u * under.a * (1.0F - top.a)) / alpha; };
    return {mix(top.r, under.r), mix(top.g, under.g), mix(top.b, under.b), alpha};
}

SrgbColor texel(const UiImage& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    const auto part = [&](std::size_t i) { return static_cast<float>(image.rgba[at + i]) / 255.0F; };
    return {part(0), part(1), part(2), part(3)};
}

// Where the 9-slice puts `at` (0 to `side`) in an image `extent` wide with corners `slice`.
float slice_source(float at, float side, float extent, float slice) {
    if (slice <= 0.0F) {
        return at / side * extent;
    }
    if (at < slice) {
        return at;
    }
    if (at > side - slice) {
        return extent - (side - at);
    }
    return slice + (at - slice) / std::max(side - 2.0F * slice, 1.0F) * (extent - 2.0F * slice);
}

}  // namespace

void to_texture_bytes(std::span<std::uint8_t> straight_rgba) {
    std::array<float, 256> linear{};
    for (std::size_t i = 0; i < linear.size(); ++i) {
        linear[i] = linear_of(static_cast<float>(i) / 255.0F);
    }
    for (std::size_t i = 0; i + 3 < straight_rgba.size(); i += 4) {
        const float alpha = static_cast<float>(straight_rgba[i + 3]) / 255.0F;
        for (std::size_t c = 0; c < 3; ++c) {
            straight_rgba[i + c] = byte_of(srgb_of(linear[straight_rgba[i + c]] * alpha));
        }
    }
}

void premultiplied_to_texture_bytes(std::span<std::uint8_t> premultiplied_rgba) {
    for (std::size_t i = 0; i + 3 < premultiplied_rgba.size(); i += 4) {
        const unsigned alpha = premultiplied_rgba[i + 3];
        for (std::size_t c = 0; c < 3; ++c) {
            const unsigned value = premultiplied_rgba[i + c];
            premultiplied_rgba[i + c] =
                alpha == 0 ? std::uint8_t{0}
                           : static_cast<std::uint8_t>(std::min(255U, (value * 255 + alpha / 2) / alpha));
        }
    }
    to_texture_bytes(premultiplied_rgba);
}

UiImage gradient_strip(std::span<const GradientStop> stops, std::uint32_t texels) {
    UiImage image{.width = texels, .height = 1, .rgba = {}};
    if (stops.empty() || texels < 2) {
        return image;
    }
    for (std::uint32_t i = 0; i < texels; ++i) {
        const float at = static_cast<float>(i) / static_cast<float>(texels - 1);
        std::size_t next = 0;
        while (next < stops.size() && stops[next].first < at) {
            ++next;
        }
        const GradientStop& after = stops[std::min(next, stops.size() - 1)];
        const GradientStop& before = stops[next == 0 ? 0 : next - 1];
        const float span = after.first - before.first;
        const float t = span > 0.0F ? std::clamp((at - before.first) / span, 0.0F, 1.0F) : 1.0F;
        const Lab from = oklab_of(before.second);
        const Lab to = oklab_of(after.second);
        const auto mix = [t](float a, float b) { return a + (b - a) * t; };
        const SrgbColor color =
            srgb_from({mix(from.l, to.l), mix(from.a, to.a), mix(from.b, to.b)}, mix(before.second.a, after.second.a));
        image.rgba.insert(image.rgba.end(), {byte_of(color.r), byte_of(color.g), byte_of(color.b), byte_of(color.a)});
    }
    return image;
}

ShadowImage box_shadow_image(SrgbColor color, float radius, float blur, float spread) {
    const float margin = std::ceil(spread + blur);
    const float slice = std::ceil(margin + blur + radius);
    const auto side = static_cast<std::uint32_t>(2.0F * slice + 2.0F);
    ShadowImage shadow{.image = {.width = side, .height = side, .rgba = {}}, .margin = margin, .slice = slice};
    const float sigma = std::max(blur / 2.0F, 0.01F);
    const float half = static_cast<float>(side) / 2.0F;
    // The shadow's own shape: the box grown by the spread.
    const float shape_half = half - margin + spread;
    const float corner = radius + spread;
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const float qx = std::abs(static_cast<float>(x) + 0.5F - half) - (shape_half - corner);
            const float qy = std::abs(static_cast<float>(y) + 0.5F - half) - (shape_half - corner);
            const float distance =
                std::hypot(std::max(qx, 0.0F), std::max(qy, 0.0F)) + std::min(std::max(qx, qy), 0.0F) - corner;
            const float coverage = 0.5F * std::erfc(distance / (sigma * std::numbers::sqrt2_v<float>));
            shadow.image.rgba.insert(shadow.image.rgba.end(), {byte_of(color.r), byte_of(color.g), byte_of(color.b),
                                                               byte_of(color.a * coverage)});
        }
    }
    return shadow;
}

UiImage diamond_image(float size, const DiamondLook& look, const UiImage* art, float art_slice) {
    constexpr int samples = 4;
    const float pad = std::ceil(look.outline_width);
    const auto extent = static_cast<std::uint32_t>(std::ceil(size + 2.0F * pad));
    const float side = size / std::numbers::sqrt2_v<float>;
    const float half = side / 2.0F;
    const float middle = static_cast<float>(extent) / 2.0F;
    UiImage image{.width = extent, .height = extent, .rgba = {}};
    for (std::uint32_t y = 0; y < extent; ++y) {
        for (std::uint32_t x = 0; x < extent; ++x) {
            float r = 0.0F;
            float g = 0.0F;
            float b = 0.0F;
            float a = 0.0F;
            for (int i = 0; i < samples * samples; ++i) {
                const float px = static_cast<float>(x) + (static_cast<float>(i % samples) + 0.5F) / samples - middle;
                const int row = i / samples;
                const float py = static_cast<float>(y) + (static_cast<float>(row) + 0.5F) / samples - middle;
                // Turned back by 45 degrees: the square's own coordinates.
                const float u = (px + py) / std::numbers::sqrt2_v<float>;
                const float v = (py - px) / std::numbers::sqrt2_v<float>;
                const float reach = std::max(std::abs(u), std::abs(v));
                SrgbColor color = SrgbColor::none();
                if (reach <= half) {
                    const float inner = half - look.border_width;
                    color = reach > inner ? over(look.border, look.fill) : look.fill;
                    // The art covers the square inside the border, as the Rust build's image node did.
                    if (reach <= inner && art != nullptr && art->width > 0 && art->height > 0) {
                        const auto source = [&](float at, std::uint32_t wide) {
                            const float s = slice_source(at + inner, 2.0F * inner, static_cast<float>(wide), art_slice);
                            return static_cast<std::uint32_t>(std::clamp(s, 0.0F, static_cast<float>(wide - 1)));
                        };
                        color = over(texel(*art, source(u, art->width), source(v, art->height)), color);
                    }
                } else if (reach <= half + look.outline_width) {
                    color = look.outline;
                }
                r += color.r * color.a;
                g += color.g * color.a;
                b += color.b * color.a;
                a += color.a;
            }
            const float weight = a > 0.0F ? 1.0F / a : 0.0F;
            image.rgba.insert(image.rgba.end(), {byte_of(r * weight), byte_of(g * weight), byte_of(b * weight),
                                                 byte_of(a / (samples * samples))});
        }
    }
    return image;
}

}  // namespace retreat::engine_ui
