// The pure pixel work: texture bytes, gradient strip, box shadow and badge diamond.
#include "retreat_engine_ui/images.hpp"

#include <gtest/gtest.h>

#include <array>

namespace retreat::engine_ui {
namespace {

using engine_api::SrgbColor;

std::array<std::uint8_t, 4> pixel(const UiImage& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (static_cast<std::size_t>(y) * image.width + x) * 4;
    return {image.rgba[at], image.rgba[at + 1], image.rgba[at + 2], image.rgba[at + 3]};
}

TEST(UiImages, texture_bytes_are_premultiplied_in_linear_light) {
    std::array<std::uint8_t, 8> straight{255, 255, 255, 128, 200, 100, 0, 255};
    to_texture_bytes(straight);
    EXPECT_EQ(straight[0], 188);  // encode(linear(1) * 128/255)
    EXPECT_EQ(straight[3], 128);
    EXPECT_EQ(straight[4], 200);  // opaque colors stay
    std::array<std::uint8_t, 4> premultiplied{128, 128, 128, 128};
    premultiplied_to_texture_bytes(premultiplied);
    EXPECT_EQ(premultiplied[0], 188);
}

TEST(UiImages, a_gradient_strip_runs_from_the_first_stop_to_the_last) {
    const std::array<GradientStop, 2> stops{GradientStop{0.0F, SrgbColor::bytes(255, 0, 0)},
                                            GradientStop{1.0F, SrgbColor::bytes(0, 0, 255)}};
    const UiImage strip = gradient_strip(stops, 16);
    ASSERT_EQ(strip.width * strip.height, 16U);
    EXPECT_EQ(strip.rgba[0], 255);
    EXPECT_EQ(strip.rgba[strip.rgba.size() - 2], 255);
}

TEST(UiImages, a_box_shadow_fades_from_its_middle_to_its_edge) {
    const ShadowImage shadow = box_shadow_image(SrgbColor(0.0F, 0.0F, 0.0F, 0.6F), 3.0F, 6.0F, 1.0F);
    EXPECT_EQ(shadow.margin, 7.0F);
    EXPECT_EQ(shadow.slice, 16.0F);
    EXPECT_EQ(pixel(shadow.image, 0, 0)[3], 0);
    EXPECT_GT(pixel(shadow.image, shadow.image.width / 2, shadow.image.height / 2)[3], 140);
}

TEST(UiImages, the_badge_is_a_diamond_with_clear_corners_and_a_border) {
    const DiamondLook look{.fill = SrgbColor::bytes(10, 20, 30),
                           .border = SrgbColor::bytes(200, 100, 50),
                           .border_width = 3.0F,
                           .outline = SrgbColor{},
                           .outline_width = 0.0F};
    const UiImage badge = diamond_image(44.0F, look, nullptr, 0.0F);
    ASSERT_EQ(badge.width, 44U);
    EXPECT_EQ(pixel(badge, 1, 1)[3], 0);
    EXPECT_EQ(pixel(badge, 22, 22), (std::array<std::uint8_t, 4>{10, 20, 30, 255}));
    EXPECT_EQ(pixel(badge, 22, 3)[0], 200);
}

}  // namespace
}  // namespace retreat::engine_ui
