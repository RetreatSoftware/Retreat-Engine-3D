// Ported from visuals.rs: motion_numbers_are_validated, ground_rect_numbers_are_validated, disc_numbers_are_validated,
// a_glow_names_its_materials, and HitFlashPhase::at.
#include "retreat_engine_api/visuals.hpp"

#include <gtest/gtest.h>

#include <limits>

namespace retreat::engine_api {
namespace {

constexpr float nan = std::numeric_limits<float>::quiet_NaN();
constexpr float infinity = std::numeric_limits<float>::infinity();

TEST(Visuals, MotionNumbersAreValidated) {
    EXPECT_TRUE(VisualMotion{}.validate());
    EXPECT_FALSE((VisualMotion{.turn = nan, .bob_height = 0.0F, .bob_seconds = 1.0F}.validate()));
    EXPECT_FALSE((VisualMotion{.turn = 0.0F, .bob_height = infinity, .bob_seconds = 1.0F}.validate()));
    EXPECT_FALSE((VisualMotion{.turn = 0.0F, .bob_height = 0.0F, .bob_seconds = -1.0F}.validate()));
}

TEST(Visuals, GroundRectNumbersAreValidated) {
    const GroundRectVisual rect{.size = {3.0F, 4.0F}, .color = {1.0F, 1.0F, 1.0F}, .opacity = 0.4F};
    EXPECT_TRUE(rect.validate());
    auto bad = rect;
    bad.size = {0.0F, 4.0F};
    EXPECT_FALSE(bad.validate());
    bad = rect;
    bad.size = {3.0F, nan};
    EXPECT_FALSE(bad.validate());
    bad = rect;
    bad.opacity = -0.1F;
    EXPECT_FALSE(bad.validate());
}

TEST(Visuals, DiscNumbersAreValidated) {
    const DiscVisual disc{.radius = 2.5F, .inner_radius = 2.4F, .color = {1.0F, 1.0F, 1.0F}, .opacity = 0.5F};
    EXPECT_TRUE(disc.validate());
    auto bad = disc;
    bad.radius = 0.0F;
    EXPECT_FALSE(bad.validate());
    bad = disc;
    bad.inner_radius = 2.5F;
    EXPECT_FALSE(bad.validate());
    bad = disc;
    bad.inner_radius = -0.1F;
    EXPECT_FALSE(bad.validate());
    bad = disc;
    bad.opacity = 1.5F;
    EXPECT_FALSE(bad.validate());
}

TEST(Visuals, CrystalNumbersAreValidated) {
    EXPECT_TRUE(CrystalVisual{}.validate());
    EXPECT_FALSE((CrystalVisual{.size = {1.0F, -1.0F, 1.0F}}.validate()));
    EXPECT_FALSE((CrystalVisual{.size = {1.0F, 1.0F, 1.0F}, .color = {}, .glow = nan}.validate()));
}

TEST(Visuals, AGlowNamesItsMaterials) {
    const MaterialGlow glow{.factors = {{.material = "crystal", .factor = 3.0F}}};
    EXPECT_EQ(glow.factor_of("crystal"), 3.0F);
    EXPECT_FALSE(glow.factor_of("eyes"));
}

TEST(Visuals, AFlashIsRedThenWhiteThenOver) {
    EXPECT_EQ(hit_flash_phase(0.0F), HitFlashPhase::Red);
    EXPECT_EQ(hit_flash_phase(0.1F), HitFlashPhase::White);
    EXPECT_EQ(hit_flash_phase(0.199F), HitFlashPhase::White);
    EXPECT_FALSE(hit_flash_phase(0.2F));
}

}  // namespace
}  // namespace retreat::engine_api
