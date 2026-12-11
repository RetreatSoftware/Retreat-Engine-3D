#include "retreat_engine_physics_spike/collision.hpp"

#include <gtest/gtest.h>

namespace {

using namespace retreat::physics;

Placed box(Vec3 center, Vec3 half, Quat rotation = {}) {
    return {.shape = Shape::cuboid(half), .center = center, .rotation = rotation};
}
Placed ball(Vec3 center, float radius) {
    return {.shape = Shape::ball(radius), .center = center, .rotation = {}};
}
Placed capsule(Vec3 center, float half_height, float radius) {
    return {.shape = Shape::capsule(half_height, radius), .center = center, .rotation = {}};
}

TEST(Collide, StackedBoxesTouchAtFourPoints) {
    Manifold m;
    ASSERT_TRUE(collide(box({0, 0, 0}, {1, 0.5F, 1}), box({0, 0.99F, 0}, {0.5F, 0.5F, 0.5F}), 0.02F, no_axis, m));
    EXPECT_EQ(m.count, 4);
    EXPECT_NEAR(m.normal.y, 1.0F, 1e-6F);
    for (int i = 0; i < m.count; ++i) {
        EXPECT_NEAR(m.points[static_cast<std::size_t>(i)].separation, -0.01F, 1e-5F);
        EXPECT_NEAR(m.points[static_cast<std::size_t>(i)].position.y, 0.495F, 1e-5F);
    }
}

TEST(Collide, TurnedBoxOnABoxKeepsFourPoints) {
    Manifold m;
    const Quat turn = quat_from_axis_angle({0, 1, 0}, 0.6F);
    ASSERT_TRUE(
        collide(box({0, 0, 0}, {0.5F, 0.5F, 0.5F}), box({0, 0.99F, 0}, {0.5F, 0.5F, 0.5F}, turn), 0.02F, no_axis, m));
    EXPECT_EQ(m.count, 4);
}

TEST(Collide, CrossedEdgesGiveOnePoint) {
    Manifold m;
    const Quat a = quat_from_axis_angle({1, 0, 0}, 0.7853982F);
    const Quat b = quat_from_axis_angle({0, 0, 1}, 0.7853982F);
    const float reach = 0.7071068F;  // from the center to the turned edge
    ASSERT_TRUE(collide(box({0, 0, 0}, {0.5F, 0.5F, 0.5F}, a), box({0, (2 * reach) - 0.01F, 0}, {0.5F, 0.5F, 0.5F}, b),
                        0.02F, no_axis, m));
    EXPECT_EQ(m.count, 1);
    EXPECT_NEAR(m.normal.y, 1.0F, 1e-5F);
    EXPECT_NEAR(m.points[0].separation, -0.01F, 1e-4F);
}

TEST(Collide, ApartBeyondTheMarginIsNoContact) {
    Manifold m;
    EXPECT_FALSE(collide(box({0, 0, 0}, {1, 1, 1}), box({2.1F, 0, 0}, {1, 1, 1}), 0.02F, no_axis, m));
    EXPECT_FALSE(collide(box({0, 0, 0}, {1, 1, 1}), ball({0, 2.0F, 0}, 0.5F), 0.02F, no_axis, m));
}

TEST(Collide, BallOnABox) {
    Manifold m;
    ASSERT_TRUE(collide(ball({0, 1.45F, 0}, 0.5F), box({0, 0, 0}, {1, 1, 1}), 0.02F, no_axis, m));
    EXPECT_EQ(m.count, 1);
    EXPECT_NEAR(m.normal.y, -1.0F, 1e-6F);  // from the ball (A) to the box (B)
    EXPECT_NEAR(m.points[0].separation, -0.05F, 1e-5F);
}

TEST(Collide, UprightCapsuleStandsOnOnePoint) {
    Manifold m;
    ASSERT_TRUE(collide(box({0, -0.5F, 0}, {5, 0.5F, 5}), capsule({0, 0.89F, 0}, 0.6F, 0.3F), 0.02F, no_axis, m));
    EXPECT_EQ(m.count, 1);
    EXPECT_NEAR(m.normal.y, 1.0F, 1e-6F);
    EXPECT_NEAR(m.points[0].separation, -0.01F, 1e-5F);
}

TEST(Collide, LyingCapsuleRestsOnTwoPoints) {
    Manifold m;
    const Quat lying = quat_from_axis_angle({0, 0, 1}, 1.5707963F);
    const Placed round{.shape = Shape::capsule(0.6F, 0.3F), .center = {0, 0.29F, 0}, .rotation = lying};
    ASSERT_TRUE(collide(box({0, -0.5F, 0}, {5, 0.5F, 5}), round, 0.02F, no_axis, m));
    EXPECT_EQ(m.count, 2);
}

TEST(Collide, CapsuleBesideACornerAndCapsules) {
    Manifold m;
    ASSERT_TRUE(collide(box({0, 0, 0}, {1, 1, 1}), capsule({1.2F, 0, 1.2F}, 0.5F, 0.3F), 0.02F, no_axis, m));
    EXPECT_NEAR(m.points[0].separation, 0.2828427F - 0.3F, 1e-5F);
    ASSERT_TRUE(collide(capsule({0, 0, 0}, 0.5F, 0.3F), capsule({0.59F, 0.2F, 0}, 0.5F, 0.3F), 0.02F, no_axis, m));
    EXPECT_NEAR(m.normal.x, 1.0F, 1e-6F);
}

}  // namespace
