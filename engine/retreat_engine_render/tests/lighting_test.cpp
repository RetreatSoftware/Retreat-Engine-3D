// The pure rules of lighting.hpp: which lamps are drawn and where the sun's cascades lie (Bevy's numbers).
#include "retreat_engine_render/lighting.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace retreat::engine_render {
namespace {

using coresdk_math::Vec3;

SceneCamera test_camera() {
    return {.eye = {0.0F, 0.0F, 0.0F}, .target = {0.0F, 0.0F, -1.0F}};
}

LampLight at(Vec3 position, float range) {
    return {.position = position, .range = range};
}

TEST(Lighting, lamps_out_of_view_are_dropped_and_the_nearest_come_first) {
    const std::vector<LampLight> lamps{at({0.0F, 0.0F, -30.0F}, 5.0F), at({0.0F, 0.0F, 30.0F}, 5.0F),
                                       at({0.0F, 0.0F, -3.0F}, 5.0F), at({100.0F, 0.0F, -5.0F}, 5.0F),
                                       at({0.0F, 0.0F, 3.0F}, 5.0F)};
    EXPECT_EQ(pick_lamps(test_camera(), 1.0F, lamps, 64), (std::vector<std::size_t>{2, 4, 0}));
    EXPECT_EQ(pick_lamps(test_camera(), 1.0F, lamps, 2), (std::vector<std::size_t>{2, 4}));
}

TEST(Lighting, cascades_reach_bevys_bounds_and_cover_their_slice) {
    const auto cascades = sun_cascades(test_camera(), 16.0F / 9.0F, {0.0F, 1.0F, 0.0F}, 4, 2048);
    ASSERT_EQ(cascades.size(), 4U);
    EXPECT_NEAR(cascades[0].far_bound, 10.0F, 1e-3F);
    EXPECT_NEAR(cascades[1].far_bound, 24.66F, 0.01F);
    EXPECT_NEAR(cascades[3].far_bound, 150.0F, 1e-2F);
    for (const Cascade& cascade : cascades) {
        // A point on the view axis just inside the far bound is inside the cascade.
        const auto& m = cascade.clip_from_world;
        const float z = -0.99F * cascade.far_bound;
        for (std::size_t row = 0; row < 3; ++row) {
            const float clip = (m[8 + row] * z) + m[12 + row];
            EXPECT_LE(std::abs(clip), 1.0F) << "far " << cascade.far_bound << " row " << row;
        }
    }
    EXPECT_EQ(sun_cascades(test_camera(), 1.0F, {0.0F, 1.0F, 0.0F}, 1, 2048).front().far_bound, 150.0F);
}

TEST(Lighting, cube_faces_look_along_each_axis_with_a_right_handed_basis) {
    for (const CubeFace& face : cube_faces()) {
        EXPECT_EQ(coresdk_math::dot(face.forward, face.up), 0.0F);
        const Vec3 right = coresdk_math::cross(face.forward, face.up);
        EXPECT_EQ(coresdk_math::length(right - face.right), 0.0F);
    }
}

}  // namespace
}  // namespace retreat::engine_render
