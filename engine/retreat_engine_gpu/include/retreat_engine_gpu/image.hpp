// Pure CPU rules about pixels and colors: the mip chain and the sRGB curve. No GPU here.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace retreat::engine_gpu {

struct MipLevel {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba{};
};

/// Number of mip levels down to 1x1.
[[nodiscard]] std::uint32_t mip_level_count(std::uint32_t width, std::uint32_t height);

/// Level 0 (a copy of `rgba`, RGBA8, `width * height * 4` bytes) and every smaller level down to 1x1, each pixel
/// the average of the stored values of the up to four pixels above it (as the Rust build's `.mip.png` textures;
/// GPU mip generation needs compute shaders, which WebGL2 lacks). Empty for a size of zero or too few bytes.
[[nodiscard]] std::vector<MipLevel> mip_chain(std::uint32_t width, std::uint32_t height,
                                              std::span<const std::uint8_t> rgba);

/// The sRGB transfer curve. Colors that commands and files give are sRGB; shading works in linear values, and the
/// scene target encodes on write (see the renderer's colour rule).
[[nodiscard]] float srgb_to_linear(float value);

}  // namespace retreat::engine_gpu
