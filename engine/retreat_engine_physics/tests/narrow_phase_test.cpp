// Contact manifolds for every pair of cuboid, ball and capsule.

#include "retreat_engine_physics/narrow_phase.hpp"

#include <gtest/gtest.h>

#include <array>
#include <numbers>

#include "retreat_coresdk_math/quat.hpp"

namespace {

using namespace retreat::engine_physics;
using retreat::coresdk_math::half_pi;
using retreat::coresdk_math::pi;
using retreat::coresdk_math::Quat;
using retreat::coresdk_math::quat_from_axis_angle;
using retreat::coresdk_math::Vec3;

constexpr float margin = 0.02F;

[[nodiscard]] Placed box(Vec3 center, Quat rotation = {}, Vec3 half = {0.5F, 0.5F, 0.5F}) {
    return {.shape = Shape::cuboid(half), .center = center, .rotation = rotation};
}
[[nodiscard]] Placed ball(Vec3 center, float radius = 0.5F) {
    return {.shape = Shape::ball(radius), .center = center, .rotation = {}};
}
[[nodiscard]] Placed capsule(Vec3 center, Quat rotation = {}, float half_height = 0.5F, float radius = 0.25F) {
    return {.shape = Shape::capsule(half_height, radius), .center = center, .rotation = rotation};
}

[[nodiscard]] bool collide_at(const Placed& a, const Placed& b, Manifold& out) {
    return collide(a, b, {.margin = margin}, out);
}

void expect_near(Vec3 actual, Vec3 expected, float tolerance = 1e-4F) {
    EXPECT_NEAR(actual.x, expected.x, tolerance);
    EXPECT_NEAR(actual.y, expected.y, tolerance);
    EXPECT_NEAR(actual.z, expected.z, tolerance);
}

[[nodiscard]] float deepest(const Manifold& m) {
    float result = m.points[0].separation;
    for (int i = 1; i < m.count; ++i) {
        result = std::min(result, m.points[static_cast<std::size_t>(i)].separation);
    }
    return result;
}

// Every pair, second shape straight above the first: the normal is +y from the first, -y swapped.
struct Stacked {
    Placed lower;
    Placed upper;  // placed so the surfaces touch exactly
    int points;
};

[[nodiscard]] std::array<Stacked, 6> stacked_pairs() {
    const Quat lying = quat_from_axis_angle({0.0F, 0.0F, 1.0F}, half_pi);
    return {
        Stacked{.lower = box({}), .upper = box({0.0F, 1.0F, 0.0F}), .points = 4},
        Stacked{.lower = box({}), .upper = ball({0.0F, 1.0F, 0.0F}), .points = 1},
        Stacked{.lower = box({}, {}, {2.0F, 0.5F, 2.0F}), .upper = capsule({0.0F, 0.75F, 0.0F}, lying), .points = 2},
        Stacked{.lower = ball({}), .upper = ball({0.0F, 1.0F, 0.0F}), .points = 1},
        Stacked{.lower = ball({}), .upper = capsule({0.0F, 1.25F, 0.0F}), .points = 1},
        Stacked{.lower = capsule({}), .upper = capsule({0.0F, 1.5F, 0.0F}), .points = 1}};
}

TEST(NarrowPhase, TouchingSeparatedAndDeepForEveryPair) {
    for (const Stacked& pair : stacked_pairs()) {
        SCOPED_TRACE(::testing::Message() << "types " << static_cast<int>(pair.lower.shape.type) << " "
                                          << static_cast<int>(pair.upper.shape.type));
        Manifold up;
        ASSERT_TRUE(collide_at(pair.lower, pair.upper, up));
        EXPECT_EQ(up.count, pair.points);
        expect_near(up.normal, {0.0F, 1.0F, 0.0F});
        EXPECT_NEAR(deepest(up), 0.0F, 1e-4F);

        Manifold down;
        ASSERT_TRUE(collide_at(pair.upper, pair.lower, down));
        expect_near(down.normal, {0.0F, -1.0F, 0.0F});
        EXPECT_NEAR(deepest(down), 0.0F, 1e-4F);

        Placed moved = pair.upper;
        moved.center.y += margin * 0.5F;  // speculative: separated but within the margin
        Manifold near;
        ASSERT_TRUE(collide_at(pair.lower, moved, near));
        EXPECT_NEAR(deepest(near), margin * 0.5F, 1e-4F);

        moved.center.y += margin;
        Manifold apart;
        EXPECT_FALSE(collide_at(pair.lower, moved, apart));
        EXPECT_EQ(apart.count, 0);

        moved = pair.upper;
        moved.center.y -= 0.2F;
        Manifold deep;
        ASSERT_TRUE(collide_at(pair.lower, moved, deep));
        EXPECT_NEAR(deepest(deep), -0.2F, 1e-4F);
        expect_near(deep.normal, {0.0F, 1.0F, 0.0F});
    }
}

TEST(NarrowPhase, FeaturesAreDistinctWithinAManifold) {
    Manifold m;
    ASSERT_TRUE(collide_at(box({}), box({0.3F, 0.99F, 0.2F}, quat_from_axis_angle({0.0F, 1.0F, 0.0F}, 0.6F)), m));
    ASSERT_EQ(m.count, 4);
    for (int i = 0; i < m.count; ++i) {
        for (int j = i + 1; j < m.count; ++j) {
            EXPECT_NE(m.points[static_cast<std::size_t>(i)].feature, m.points[static_cast<std::size_t>(j)].feature);
        }
    }
}

TEST(NarrowPhase, CrossedEdgesGiveOnePoint) {
    const Placed lower = box({}, quat_from_axis_angle({1.0F, 0.0F, 0.0F}, pi / 4.0F));
    const float reach = std::numbers::sqrt2_v<float>;
    const Placed upper = box({0.0F, reach - 0.01F, 0.0F}, quat_from_axis_angle({0.0F, 0.0F, 1.0F}, pi / 4.0F));
    Manifold m;
    ASSERT_TRUE(collide_at(lower, upper, m));
    EXPECT_EQ(m.count, 1);
    expect_near(m.normal, {0.0F, 1.0F, 0.0F});
    EXPECT_NEAR(m.points[0].separation, -0.01F, 1e-4F);
    expect_near(m.points[0].position, {0.0F, (reach - 0.01F) * 0.5F, 0.0F});
}

TEST(NarrowPhase, RotatedRoundShapesAgainstATiltedBox) {
    const Quat tilt = quat_from_axis_angle({0.0F, 0.0F, 1.0F}, 0.4F);
    const Vec3 up = rotate(tilt, {0.0F, 1.0F, 0.0F});
    Manifold m;
    ASSERT_TRUE(collide_at(box({}, tilt), ball(up * 0.99F), m));
    expect_near(m.normal, up);
    EXPECT_NEAR(m.points[0].separation, -0.01F, 1e-4F);
    ASSERT_TRUE(collide_at(capsule(up * 1.24F, tilt), box({}, tilt), m));
    expect_near(m.normal, -up);
}

TEST(NarrowPhase, ABallPastAFaceEdgeGetsTheTrueDirection) {
    // Just past the +x edge of the top face: within the snap angle, yet not above the face.
    Manifold m;
    ASSERT_TRUE(collide_at(box({}), ball({0.51F, 0.99F, 0.0F}), m));
    EXPECT_GT(m.normal.x, 0.01F);
    EXPECT_NEAR(length(m.normal), 1.0F, 1e-5F);
    EXPECT_NEAR(m.points[0].separation, std::sqrt((0.01F * 0.01F) + (0.49F * 0.49F)) - 0.5F, 1e-4F);
}

TEST(NarrowPhase, SegmentThroughABoxPushesOutOfTheNearestFace) {
    Manifold m;
    ASSERT_TRUE(collide_at(box({}, {}, {2.0F, 0.5F, 2.0F}), capsule({0.0F, 0.9F, 0.0F}), m));
    expect_near(m.normal, {0.0F, 1.0F, 0.0F});
    EXPECT_LT(deepest(m), -0.2F);
}

TEST(NarrowPhase, DegenerateInputs) {
    Manifold m;
    // Coincident centers: a fixed up direction, never NaN.
    ASSERT_TRUE(collide_at(ball({}), ball({}), m));
    expect_near(m.normal, {0.0F, 1.0F, 0.0F});
    EXPECT_EQ(m.points[0].separation, -1.0F);
    ASSERT_TRUE(collide_at(box({}), box({}), m));
    EXPECT_NEAR(length(m.normal), 1.0F, 1e-5F);
    ASSERT_TRUE(collide_at(box({}), ball({}), m));
    EXPECT_NEAR(length(m.normal), 1.0F, 1e-5F);
    // A capsule of no height is a ball.
    ASSERT_TRUE(collide_at(capsule({}, {}, 0.0F, 0.5F), ball({0.0F, 1.0F, 0.0F}), m));
    EXPECT_NEAR(m.points[0].separation, 0.0F, 1e-5F);
    // Very flat and very long boxes.
    ASSERT_TRUE(collide_at(box({}, {}, {100.0F, 0.001F, 100.0F}), box({0.0F, 0.5F, 0.0F}), m));
    EXPECT_EQ(m.count, 4);
    // Far from the origin.
    ASSERT_TRUE(collide_at(box({5000.0F, 0.0F, -5000.0F}), box({5000.0F, 0.99F, -5000.0F}), m));
    EXPECT_EQ(m.count, 4);
}

TEST(NarrowPhase, ParallelCapsulesGetTwoPoints) {
    const Quat lying = quat_from_axis_angle({0.0F, 0.0F, 1.0F}, half_pi);
    Manifold m;
    ASSERT_TRUE(collide_at(capsule({}, lying), capsule({0.2F, 0.49F, 0.0F}, lying), m));
    ASSERT_EQ(m.count, 2);
    EXPECT_NEAR(m.points[0].separation, -0.01F, 1e-4F);
    EXPECT_NEAR(m.points[1].separation, -0.01F, 1e-4F);
    EXPECT_NE(m.points[0].feature, m.points[1].feature);
}

TEST(NarrowPhase, HysteresisKeepsTheAxisOnlyWhileItPointsTheSameWay) {
    Manifold first;
    ASSERT_TRUE(collide_at(box({}), box({0.0F, 0.99F, 0.0F}), first));
    // Barely better along x than y: the previous y axis is kept.
    const Placed corner = box({0.9905F, 0.99F, 0.0F});
    Manifold fresh;
    ASSERT_TRUE(collide_at(box({}), corner, fresh));
    expect_near(fresh.normal, {1.0F, 0.0F, 0.0F});
    Manifold kept;
    ASSERT_TRUE(collide(box({}), corner, {.margin = margin, .previous_axis = first.axis}, kept));
    expect_near(kept.normal, {0.0F, 1.0F, 0.0F});
    // The same face id on the other side of the box is another face: not kept.
    Manifold below;
    ASSERT_TRUE(collide(box({}), box({0.9905F, -0.99F, 0.0F}), {.margin = margin, .previous_axis = first.axis}, below));
    EXPECT_NE(below.axis, first.axis);
}

TEST(NarrowPhase, ARoundContactOnAnotherFaceHasOtherFeatures) {
    // A ball deep near a box edge: the shallowest face flips from +y to +x with a tiny move.
    const Placed block = box({});
    const CollideInput input{.margin = 0.02F};
    Manifold up;
    Manifold side;
    ASSERT_TRUE(collide(block, ball({0.44F, 0.45F, 0.0F}, 0.3F), input, up));
    ASSERT_TRUE(collide(block, ball({0.45F, 0.44F, 0.0F}, 0.3F), input, side));
    EXPECT_NE(up.points[0].feature, side.points[0].feature);
}

}  // namespace
