#include "retreat_engine_gpu/image.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <utility>

namespace retreat::engine_gpu {
namespace {

constexpr std::size_t channels = 4;

MipLevel half_of(const MipLevel& above) {
    MipLevel below{.width = std::max(above.width / 2, 1U), .height = std::max(above.height / 2, 1U)};
    below.rgba.resize(std::size_t{below.width} * below.height * channels);
    // Plain pointers and one offset per source pixel: this runs over every texture of every model, and a debug
    // build spent 60% of a model load in the checked indexing of the old per-channel loops. Same sums, same bits.
    const std::uint8_t* const source = above.rgba.data();
    std::uint8_t* out = below.rgba.data();
    for (std::uint32_t y = 0; y < below.height; ++y) {
        const std::size_t row_0 = std::size_t{std::min(y * 2, above.height - 1)} * above.width;
        const std::size_t row_1 = std::size_t{std::min(y * 2 + 1, above.height - 1)} * above.width;
        for (std::uint32_t x = 0; x < below.width; ++x) {
            const std::uint32_t column_0 = std::min(x * 2, above.width - 1);
            const std::uint32_t column_1 = std::min(x * 2 + 1, above.width - 1);
            const std::uint8_t* const p00 = source + ((row_0 + column_0) * channels);
            const std::uint8_t* const p01 = source + ((row_0 + column_1) * channels);
            const std::uint8_t* const p10 = source + ((row_1 + column_0) * channels);
            const std::uint8_t* const p11 = source + ((row_1 + column_1) * channels);
            for (std::size_t channel = 0; channel < channels; ++channel) {
                const std::uint32_t sum = std::uint32_t{p00[channel]} + p01[channel] + p10[channel] + p11[channel];
                *out++ = static_cast<std::uint8_t>((sum + 2) / 4);
            }
        }
    }
    return below;
}

}  // namespace

std::uint32_t mip_level_count(std::uint32_t width, std::uint32_t height) {
    return static_cast<std::uint32_t>(std::bit_width(std::max(width, height)));
}

std::vector<MipLevel> mip_chain(std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> rgba) {
    std::vector<MipLevel> levels;
    const std::size_t size = std::size_t{width} * height * channels;
    if (size == 0 || rgba.size() < size) {
        return levels;
    }
    levels.push_back(
        {.width = width, .height = height, .rgba = {rgba.begin(), rgba.begin() + static_cast<std::ptrdiff_t>(size)}});
    while (levels.back().width > 1 || levels.back().height > 1) {
        MipLevel next = half_of(levels.back());
        levels.push_back(std::move(next));
    }
    return levels;
}

float srgb_to_linear(float value) {
    // Display colours only, never simulation, so libm's pow is allowed here.
    return value <= 0.04045F ? value / 12.92F : std::pow((value + 0.055F) / 1.055F, 2.4F);
}

}  // namespace retreat::engine_gpu
