#include "retreat_engine_physics/shape.hpp"

#include <gtest/gtest.h>

#include <limits>

#include "retreat_coresdk_math/trig.hpp"

namespace {

using namespace retreat::engine_physics;
using retreat::coresdk_math::Quat;
using retreat::coresdk_math::quat_from_axis_angle;
using retreat::coresdk_math::Vec3;

TEST(PhysicsShape, BoundsOfEachShape) {
    const Aabb cuboid = bounds_of(Shape::cuboid({1.0F, 2.0F, 3.0F}), {10.0F, 0.0F, 0.0F}, Quat{});
    EXPECT_EQ(cuboid.low, Vec3(9.0F, -2.0F, -3.0F));
    EXPECT_EQ(cuboid.high, Vec3(11.0F, 2.0F, 3.0F));
    const Aabb ball = bounds_of(Shape::ball(0.5F), {1.0F, 1.0F, 1.0F}, Quat{});
    EXPECT_EQ(ball.low, Vec3(0.5F, 0.5F, 0.5F));
    const Aabb capsule = bounds_of(Shape::capsule(1.0F, 0.25F), {}, Quat{});
    EXPECT_EQ(capsule.high, Vec3(0.25F, 1.25F, 0.25F));
}

TEST(PhysicsShape, RotatedCuboidBoundsGrowToTheTurnedBox) {
    const Quat quarter = quat_from_axis_angle({0.0F, 1.0F, 0.0F}, retreat::coresdk_math::half_pi);
    const Aabb box = bounds_of(Shape::cuboid({1.0F, 1.0F, 3.0F}), {}, quarter);
    EXPECT_NEAR(box.high.x, 3.0F, 1e-5F);
    EXPECT_NEAR(box.high.z, 1.0F, 1e-5F);
}

TEST(PhysicsShape, OverlapIncludesTouchingAndRejectsNaN) {
    const Aabb a(Vec3(0.0F, 0.0F, 0.0F), Vec3(1.0F, 1.0F, 1.0F));
    const Aabb touching(Vec3(1.0F, 0.0F, 0.0F), Vec3(2.0F, 1.0F, 1.0F));
    const Aabb apart(Vec3(1.5F, 0.0F, 0.0F), Vec3(2.0F, 1.0F, 1.0F));
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    const Aabb broken(Vec3(nan, 0.0F, 0.0F), Vec3(nan, 1.0F, 1.0F));
    EXPECT_TRUE(overlaps(a, touching));
    EXPECT_FALSE(overlaps(a, apart));
    EXPECT_FALSE(overlaps(a, broken));
    EXPECT_EQ(grown(a, 0.5F).low, Vec3(-0.5F, -0.5F, -0.5F));
}

TEST(PhysicsShape, ValidityNeedsFinitePositiveSizes) {
    constexpr float inf = std::numeric_limits<float>::infinity();
    EXPECT_TRUE(is_valid(Shape::cuboid({1.0F, 1.0F, 1.0F})));
    EXPECT_FALSE(is_valid(Shape::cuboid({1.0F, 0.0F, 1.0F})));
    EXPECT_FALSE(is_valid(Shape::ball(inf)));
    EXPECT_FALSE(is_valid(Shape::ball(-1.0F)));
    EXPECT_TRUE(is_valid(Shape::capsule(0.0F, 0.5F)));
    EXPECT_FALSE(is_valid(Shape::capsule(-0.1F, 0.5F)));
}

}  // namespace
