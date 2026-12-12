#include "retreat_engine_gpu/image.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace retreat::engine_gpu {
namespace {

TEST(Image, the_mip_chain_goes_down_to_one_pixel_and_averages_stored_values) {
    EXPECT_EQ(mip_level_count(1, 1), 1U);
    EXPECT_EQ(mip_level_count(4, 2), 3U);
    const std::vector<std::uint8_t> pixels{0, 0, 0, 255, 200, 100, 40, 255};
    const std::vector<MipLevel> levels = mip_chain(2, 1, pixels);
    ASSERT_EQ(levels.size(), 2U);
    EXPECT_EQ(levels[1].rgba, (std::vector<std::uint8_t>{100, 50, 20, 255}));
    EXPECT_TRUE(mip_chain(2, 2, pixels).empty());
}

TEST(Image, srgb_to_linear_keeps_the_ends_and_darkens_the_middle) {
    EXPECT_FLOAT_EQ(srgb_to_linear(0.0F), 0.0F);
    EXPECT_NEAR(srgb_to_linear(1.0F), 1.0F, 1e-6F);
    EXPECT_NEAR(srgb_to_linear(0.5F), 0.214F, 1e-3F);
}

}  // namespace
}  // namespace retreat::engine_gpu
