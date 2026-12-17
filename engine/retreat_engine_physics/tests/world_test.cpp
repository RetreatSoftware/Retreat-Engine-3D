// What the world does: settling, stacking, sleeping and waking, friction, restitution, characters, filters.
#include <gtest/gtest.h>

#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/scalar.hpp"
#include "world_scenes.hpp"

namespace {

using namespace retreat::engine_physics;
using namespace retreat::engine_physics::test;
using retreat::coresdk_math::abs_of;
using retreat::coresdk_math::max_of;
using retreat::coresdk_math::min_of;
using retreat::coresdk_math::quat_from_axis_angle;
using retreat::coresdk_math::rotate;

BodyId add(World& world, const BodyDesc& body) {
    const auto id = world.add(body);
    EXPECT_TRUE(id.has_value()) << body.key.text();
    return id.value_or(BodyId{});
}

std::vector<BodyId> add_all(World& world, const std::vector<BodyDesc>& bodies) {
    std::vector<BodyId> ids;
    ids.reserve(bodies.size());
    for (const BodyDesc& body : bodies) {
        ids.push_back(add(world, body));
    }
    return ids;
}

StepStats step(World& world, int ticks = 1) {
    StepStats stats;
    for (int i = 0; i < ticks; ++i) {
        const auto result = world.step();
        EXPECT_TRUE(result.has_value()) << result.error().message;
        stats = result.value_or(StepStats{});
    }
    return stats;
}

const MovingBody& body_of(const World& world, BodyId id) {
    return world.bodies().moving(id);
}

float fastest(const World& world) {
    float speed = 0.0F;
    for (const MovingBody& body : world.bodies().moving_slots()) {
        if (body.alive) {
            speed = max_of(speed, length(body.linear));
        }
    }
    return speed;
}

float deepest_overlap(const World& world) {
    float deepest = 0.0F;
    for (const Contact& contact : world.contacts()) {
        for (int i = 0; i < contact.count; ++i) {
            deepest = min_of(deepest, contact.points[static_cast<std::size_t>(i)].point.separation);
        }
    }
    return -deepest;
}

TEST(Settling, TheBoxesSceneRestsAsItsScriptDescribes) {
    World world;
    const std::vector<BodyId> ids = add_all(world, boxes_scene());
    step(world, 281);  // the script's two waits
    EXPECT_NEAR(body_of(world, ids[2]).position.y, 1.25F, 0.01F);
    EXPECT_NEAR(body_of(world, ids[3]).position.y, 0.3F, 0.01F);
    EXPECT_GT(body_of(world, ids[3]).position.x, 0.7F);
    EXPECT_NEAR(body_of(world, ids[4]).position.y, 0.2F, 0.01F);
    step(world, 200);
    for (std::size_t i = 2; i < ids.size(); ++i) {
        EXPECT_TRUE(body_of(world, ids[i]).asleep) << i;
    }
}

TEST(Stacking, ATowerOfTenStandsStillAndSleeps) {
    World world;
    add(world, floor_box());
    BodyId top;
    for (int i = 0; i < 10; ++i) {
        top = add(world, cube("box_" + std::to_string(i), {0.0F, 0.25F + (0.5F * static_cast<float>(i)), 0.0F}, 0.5F));
    }
    step(world, 640);
    EXPECT_NEAR(body_of(world, top).position.y, 4.75F, 0.05F);
    EXPECT_NEAR(body_of(world, top).position.x, 0.0F, 0.02F);
    EXPECT_NEAR(body_of(world, top).position.z, 0.0F, 0.02F);
    EXPECT_TRUE(body_of(world, top).asleep);
}

TEST(Stacking, APyramidStandsAndSleeps) {
    World world;
    add(world, floor_box());
    std::vector<BodyId> ids;
    std::vector<Vec3> starts;
    constexpr int base = 5;
    for (int row = 0; row < base; ++row) {
        for (int i = 0; i < base - row; ++i) {
            const Vec3 start{(static_cast<float>(i) * 0.52F) + (static_cast<float>(row) * 0.26F),
                             0.25F + (0.5F * static_cast<float>(row)), 0.0F};
            starts.push_back(start);
            ids.push_back(add(world, cube("p_" + std::to_string(row) + "_" + std::to_string(i), start, 0.5F)));
        }
    }
    step(world, 640);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        EXPECT_LT(length(body_of(world, ids[i]).position - starts[i]), 0.06F) << i;
        EXPECT_TRUE(body_of(world, ids[i]).asleep) << i;
    }
}

TEST(Settling, FortyBoxesComeToRestWithoutPassingThroughOrExploding) {
    World world;
    add_all(world, box_rain(40, false));  // the first four rows of the 10 x 10 grid
    float highest = 0.0F;
    for (int i = 0; i < 400; ++i) {
        step(world);
        highest = max_of(highest, fastest(world));
    }
    EXPECT_LT(highest, 12.0F);  // falling about 3 m; anything faster is an explosion
    EXPECT_LT(fastest(world), 0.1F);
    EXPECT_LT(deepest_overlap(world), 0.03F);
    for (const MovingBody& body : world.bodies().moving_slots()) {
        EXPECT_GT(body.position.y, body.shape.half.y - 0.03F) << body.key.text();
        EXPECT_LT(abs_of(body.position.x), 6.0F) << body.key.text();
        EXPECT_LT(abs_of(body.position.z), 6.0F) << body.key.text();
    }
    EXPECT_EQ(step(world, 600).awake, 0U);
}

TEST(Tunnelling, AFastBoxStopsAtAThinWall) {
    for (const float speed : {20.0F, 60.0F, 150.0F}) {
        World world;
        add(world, fixed_box("wall", {5.0F, 0.0F, 0.0F}, {0.05F, 2.0F, 2.0F}));
        const BodyId bullet = add(world, cube("bullet", {}, 0.2F));
        ASSERT_TRUE(world.set_linear_velocity(bullet, {speed, 0.0F, 0.0F}).has_value());
        step(world, 64);
        EXPECT_LT(body_of(world, bullet).position.x, 4.9F) << speed;
    }
}

TEST(Limits, SpeedsAreCapped) {
    World world;
    const BodyId id = add(world, cube("fast", {}, 1.0F));
    ASSERT_TRUE(world.set_linear_velocity(id, {10000.0F, 0.0F, 0.0F}).has_value());
    ASSERT_TRUE(world.set_angular_velocity(id, {0.0F, 10000.0F, 0.0F}).has_value());
    step(world);
    EXPECT_LE(length(body_of(world, id).linear), 256.1F);
    EXPECT_LE(length(body_of(world, id).angular), 100.1F);
    EXPECT_LE(body_of(world, id).position.x, 4.01F);
}

TEST(Limits, ASpeedTooLargeToSquareMovesAtTheCapInsteadOfStopping) {
    World world;
    const BodyId id = add(world, cube("fast", {}, 1.0F));
    ASSERT_TRUE(world.set_linear_velocity(id, {1.0e20F, 0.0F, 0.0F}).has_value());
    step(world);
    EXPECT_NEAR(body_of(world, id).linear.x, 256.0F, 0.01F);
    EXPECT_NEAR(body_of(world, id).position.x, 4.0F, 0.01F);
}

struct Stack {
    World world;
    BodyId low;
    BodyId high;
};

Stack sleeping_stack() {
    Stack stack;
    add(stack.world, floor_box());
    stack.low = add(stack.world, cube("low", {0.0F, 0.25F, 0.0F}, 0.5F));
    stack.high = add(stack.world, cube("high", {0.0F, 0.75F, 0.0F}, 0.5F));
    step(stack.world, 200);
    EXPECT_TRUE(body_of(stack.world, stack.low).asleep);
    EXPECT_TRUE(body_of(stack.world, stack.high).asleep);
    return stack;
}

TEST(Sleeping, SleepersAreNotSolvedAndKeepTheirBits) {
    Stack stack = sleeping_stack();
    const std::uint64_t before = stack.world.full_hash();
    const StepStats stats = step(stack.world, 64);
    EXPECT_EQ(stats.constraints, 0U);
    EXPECT_EQ(stats.awake, 0U);
    EXPECT_GT(stats.contacts, 0U);
    EXPECT_EQ(stack.world.full_hash(), before);
}

TEST(Sleeping, ATouchWakesTheWholeStack) {
    Stack stack = sleeping_stack();
    const BodyId ball = add(stack.world, desc("ball", BodyKind::Dynamic, Shape::ball(0.2F), {-2.0F, 0.25F, 0.0F}));
    ASSERT_TRUE(stack.world.set_linear_velocity(ball, {6.0F, 0.0F, 0.0F}).has_value());
    step(stack.world, 24);
    EXPECT_FALSE(body_of(stack.world, stack.high).asleep);
    EXPECT_GT(body_of(stack.world, stack.low).position.x, 0.01F);
}

TEST(Sleeping, APushWakesAndTheBodySleepsAgainOnlyAfterTheStillTime) {
    Stack stack = sleeping_stack();
    ASSERT_TRUE(stack.world.add_linear_velocity(stack.high, {0.0F, 0.01F, 0.0F}).has_value());
    EXPECT_FALSE(body_of(stack.world, stack.high).asleep);
    step(stack.world, 1);
    EXPECT_FALSE(body_of(stack.world, stack.low).asleep);  // its island woke with it
    step(stack.world, 30);
    EXPECT_FALSE(body_of(stack.world, stack.high).asleep);  // 31 of the 32 still ticks
    step(stack.world, 40);
    EXPECT_TRUE(body_of(stack.world, stack.high).asleep);
}

TEST(Sleeping, TeleportingOrRemovingASupportLetsTheRestFall) {
    for (const bool removes : {false, true}) {
        Stack stack = sleeping_stack();
        if (removes) {
            ASSERT_TRUE(stack.world.remove(stack.low).has_value());
            EXPECT_EQ(stack.world.remove(stack.low).error(), PhysicsError::UnknownBody);
        } else {
            ASSERT_TRUE(stack.world.teleport(stack.low, {3.0F, 0.25F, 0.0F}).has_value());
            EXPECT_EQ(body_of(stack.world, stack.low).position, Vec3(3.0F, 0.25F, 0.0F));
        }
        step(stack.world, 64);
        EXPECT_NEAR(body_of(stack.world, stack.high).position.y, 0.25F, 0.02F) << removes;
    }
}

TEST(Sleeping, AFixedBodyPlacedIntoASleeperWakesIt) {
    Stack stack = sleeping_stack();
    add(stack.world, fixed_box("pillar", {0.3F, 0.75F, 0.0F}, {0.1F, 0.3F, 0.3F}));
    EXPECT_FALSE(body_of(stack.world, stack.high).asleep);
}

// A box on a ramp of `degrees`, run for one second; its speed down the slope.
float speed_on_slope(float degrees, float friction) {
    World world;
    const Quat tilt = quat_from_axis_angle({0.0F, 0.0F, 1.0F}, degrees * std::numbers::pi_v<float> / 180.0F);
    BodyDesc ramp = fixed_box("ramp", {}, {20.0F, 0.5F, 5.0F}, tilt);
    ramp.friction = friction;
    add(world, ramp);
    BodyDesc box = cube("box", rotate(tilt, {0.0F, 0.75F, 0.0F}), 0.5F);
    box.rotation = tilt;
    box.friction = friction;
    const BodyId id = add(world, box);
    step(world, 64);
    return length(body_of(world, id).linear);
}

TEST(Friction, HoldsOnAGentleSlopeAndSlidesOnASteepOne) {
    EXPECT_LT(speed_on_slope(20.0F, 0.5F), 0.02F);  // tan 20 = 0.36 < 0.5
    // g (sin 35 - 0.5 cos 35) = 1.61 m/s^2
    EXPECT_NEAR(speed_on_slope(35.0F, 0.5F), 1.61F, 0.15F);
    // g sin 20 = 3.36 m/s^2
    EXPECT_NEAR(speed_on_slope(20.0F, 0.0F), 3.36F, 0.15F);
}

// The highest point of a ball's center after its first landing from `height` above the floor.
float rebound(float restitution, float height) {
    World world;
    BodyDesc floor = floor_box();
    floor.restitution = restitution;
    add(world, floor);
    BodyDesc ball = desc("ball", BodyKind::Dynamic, Shape::ball(0.25F), {0.0F, 0.25F + height, 0.0F});
    ball.restitution = restitution;
    const BodyId id = add(world, ball);
    bool landed = false;
    float apex = 0.0F;
    for (int i = 0; i < 128; ++i) {
        step(world);
        const float y = body_of(world, id).position.y - 0.25F;
        landed = landed || y < 0.02F;
        if (landed) {
            apex = max_of(apex, y);
        }
    }
    EXPECT_TRUE(landed);
    return apex;
}

TEST(Restitution, ABouncyBallRisesToTheSquareOfItsBounciness) {
    EXPECT_NEAR(rebound(0.8F, 2.0F), 0.64F * 2.0F, 0.2F);
    EXPECT_LT(rebound(0.0F, 2.0F), 0.03F);
    EXPECT_LT(rebound(0.8F, 0.03F), 0.03F);  // below the threshold speed: no bounce
}

TEST(Restitution, ABouncingBallComesToRest) {
    World world;
    add(world, floor_box());
    BodyDesc ball = desc("ball", BodyKind::Dynamic, Shape::ball(0.25F), {0.0F, 2.0F, 0.0F});
    ball.restitution = 1.0F;  // averaged with the floor's 0
    const BodyId id = add(world, ball);
    step(world, 640);
    EXPECT_TRUE(body_of(world, id).asleep);
}

TEST(Characters, HaveNoGravityNoRotationNoFrictionAndNeverSleep) {
    World world;
    add(world, floor_box());
    const BodyId air = add(world, desc("air", BodyKind::Character, Shape::capsule(0.6F, 0.3F), {5.0F, 3.0F, 0.0F}));
    const BodyId walker =
        add(world, desc("walker", BodyKind::Character, Shape::capsule(0.6F, 0.3F), {0.0F, 0.9F, 0.0F}));
    EXPECT_EQ(world.set_angular_velocity(walker, {0.0F, 1.0F, 0.0F}).error(), PhysicsError::RotationLocked);
    step(world, 100);
    EXPECT_EQ(body_of(world, air).position, Vec3(5.0F, 3.0F, 0.0F));
    EXPECT_FALSE(body_of(world, walker).asleep);
    ASSERT_TRUE(world.set_linear_velocity(walker, {1.0F, -0.5F, 0.0F}).has_value());
    step(world, 64);
    EXPECT_NEAR(body_of(world, walker).linear.x, 1.0F, 0.01F);
    EXPECT_NEAR(body_of(world, walker).position.y, 0.9F, 0.02F);
    EXPECT_EQ(body_of(world, walker).rotation, Quat{});
}

TEST(Intangible, AMovingBodyPassesThroughMovingBodiesButNotTheFloor) {
    World world;
    add(world, floor_box());
    const BodyId ghost = add(world, cube("ghost", {-1.0F, 0.25F, 0.0F}, 0.5F));
    const BodyId crate = add(world, cube("crate", {0.0F, 0.25F, 0.0F}, 0.5F));
    ASSERT_TRUE(world.set_intangible(ghost, true).has_value());
    ASSERT_TRUE(world.set_linear_velocity(ghost, {6.0F, 0.0F, 0.0F}).has_value());
    step(world, 20);
    EXPECT_GT(body_of(world, ghost).position.x, 0.2F);
    EXPECT_NEAR(body_of(world, ghost).position.y, 0.25F, 0.02F);
    EXPECT_NEAR(body_of(world, crate).position.x, 0.0F, 0.001F);
}

TEST(Intangible, AFixedBodyLetsSleepersFallThroughAndWakesThoseInsideWhenItReturns) {
    World world;
    add(world, floor_box());
    const BodyId shelf = add(world, fixed_box("shelf", {0.0F, 1.0F, 0.0F}, {1.0F, 0.1F, 1.0F}));
    const BodyId box = add(world, cube("box", {0.0F, 1.35F, 0.0F}, 0.5F));
    step(world, 100);
    ASSERT_TRUE(body_of(world, box).asleep);
    const World snapshot = world;
    ASSERT_TRUE(world.set_intangible(shelf, true).has_value());
    EXPECT_FALSE(body_of(world, box).asleep);
    step(world, 100);
    EXPECT_NEAR(body_of(world, box).position.y, 0.25F, 0.02F);
    EXPECT_TRUE(body_of(world, box).asleep);
    EXPECT_TRUE(world.bodies().is_intangible(shelf));
    EXPECT_FALSE(snapshot.bodies().is_intangible(shelf));  // the flag is part of the snapshot

    // A door closing on a sleeper wakes it.
    const BodyId door = add(world, fixed_box("door", {0.0F, 2.0F, 0.0F}, {0.1F, 0.5F, 1.0F}));
    ASSERT_TRUE(world.set_intangible(door, true).has_value());
    const BodyId sleeper = add(world, cube("sleeper", {0.0F, 1.75F, 0.0F}, 0.5F));
    ASSERT_TRUE(world.teleport(box, {0.0F, 1.75F, 0.0F}).has_value());
    ASSERT_TRUE(world.remove(sleeper).has_value());
    step(world, 1);
    ASSERT_TRUE(world.set_intangible(shelf, false).has_value());
    step(world, 200);
    ASSERT_TRUE(world.set_intangible(door, false).has_value());
    EXPECT_FALSE(body_of(world, box).asleep);
}

TEST(Intangible, AFixedBoxStopsCoveringItsNeighboursFace) {
    World world;
    const BodyId left = add(world, fixed_box("left", {0.0F, -0.5F, 0.0F}, {0.5F, 0.5F, 0.5F}));
    const BodyId right = add(world, fixed_box("right", {1.0F, -0.5F, 0.0F}, {0.5F, 0.5F, 0.5F}));
    constexpr FaceMask towards_right = face_bit(0, false);
    EXPECT_EQ(world.bodies().internal_faces(left) & towards_right, towards_right);
    ASSERT_TRUE(world.set_intangible(right, true).has_value());
    EXPECT_EQ(world.bodies().internal_faces(left) & towards_right, 0);
    ASSERT_TRUE(world.set_intangible(right, false).has_value());
    EXPECT_EQ(world.bodies().internal_faces(left) & towards_right, towards_right);
}

// Speeds are capped before solving, so only coordinates near the float limit can still overflow: here the
// origin leaves the range while the body turns about its far-off center.
TEST(NonFinite, TheBrokenIslandStaysPutAndIsNamedWhileOthersStep) {
    World world;
    add(world, floor_box());
    BodyDesc far = cube("far_spinner", {3.0e38F, -3.0e38F, 0.0F}, 1.0F);
    far.shape_offset = {0.0F, 3.0e38F, 0.0F};
    const BodyId broken = add(world, far);
    ASSERT_TRUE(world.set_angular_velocity(broken, {0.0F, 0.0F, 100.0F}).has_value());
    const BodyId other = add(world, cube("other", {0.0F, 0.7F, 0.0F}, 1.0F));
    const auto result = world.step();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, StepErrorCode::NotFinite);
    EXPECT_NE(result.error().message.find("`far_spinner`"), std::string::npos) << result.error().message;
    EXPECT_EQ(result.error().message.find("`other`"), std::string::npos) << result.error().message;
    EXPECT_EQ(body_of(world, broken).position, Vec3(3.0e38F, -3.0e38F, 0.0F));
    EXPECT_EQ(body_of(world, broken).angular, Vec3{});
    EXPECT_LT(body_of(world, other).position.y, 0.7F);
    EXPECT_TRUE(world.step().has_value());  // nothing broken is left behind
}

TEST(NonFinite, AHugeCoordinateIsSteppedAndAnInfiniteCenterRefused) {
    World world;
    add(world, floor_box());
    add(world, cube("far", {3.0e38F, 0.0F, 0.0F}, 1.0F));
    step(world, 2);  // its grid cell is the highest one; the query must still end
    BodyDesc beyond = cube("beyond", {3.0e38F, 0.0F, 0.0F}, 1.0F);
    beyond.shape_offset = {3.0e38F, 0.0F, 0.0F};
    EXPECT_EQ(world.add(beyond).error(), PhysicsError::NonFinite);
}

TEST(Errors, MaterialsThatWouldAddEnergyAreRefused) {
    World world;
    for (const auto& [friction, restitution] :
         {std::pair{-0.1F, 0.0F}, std::pair{0.5F, -0.1F}, std::pair{0.5F, 1.1F}}) {
        BodyDesc body = cube("bad", {}, 1.0F);
        body.friction = friction;
        body.restitution = restitution;
        EXPECT_EQ(world.add(body).error(), PhysicsError::InvalidMaterial) << friction << ' ' << restitution;
        body.kind = BodyKind::Fixed;
        EXPECT_EQ(world.add(body).error(), PhysicsError::InvalidMaterial) << friction << ' ' << restitution;
    }
}

TEST(Intangible, AMovingBodyPassesThroughAnIntangibleFixedBody) {
    World world;
    const BodyId floor = add(world, floor_box());
    const BodyId ghost = add(world, cube("ghost", {0.0F, 0.25F, 0.0F}, 0.5F));
    ASSERT_TRUE(world.set_intangible(ghost, true).has_value());
    ASSERT_TRUE(world.set_intangible(floor, true).has_value());
    step(world, 30);
    EXPECT_LT(body_of(world, ghost).position.y, -0.5F);
}

TEST(Errors, FixedBodiesRefuseMotion) {
    World world;
    const BodyId floor = add(world, floor_box());
    EXPECT_EQ(world.set_linear_velocity(floor, {}).error(), PhysicsError::StaticBody);
    EXPECT_EQ(world.add_linear_velocity(floor, {}).error(), PhysicsError::StaticBody);
    EXPECT_EQ(world.teleport(floor, {}).error(), PhysicsError::StaticBody);
    EXPECT_EQ(world.remove(floor).error(), PhysicsError::StaticBody);
    EXPECT_EQ(world.add(floor_box()).error(), PhysicsError::DuplicateKey);
}

}  // namespace
