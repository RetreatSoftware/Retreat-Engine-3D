// Continuous collision of characters: no tunneling through thin walls and floors, whether the character drives
// there itself or is pushed within a tick.
#include "../src/ccd.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <string>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_physics/world.hpp"
#include "world_scenes.hpp"

namespace retreat::engine_physics::test {
namespace {

constexpr float radius = 0.35F;
constexpr float half_height = 0.55F;
constexpr float wall_half = 0.05F;  // a 0.1 m wall

[[nodiscard]] BodyId add(World& world, const BodyDesc& body) {
    const auto id = world.add(body);
    EXPECT_TRUE(id.has_value()) << body.key.text();
    return id.value_or(BodyId{});
}

[[nodiscard]] BodyDesc character(Vec3 position) {
    return desc("hero", BodyKind::Character, Shape::capsule(half_height, radius), position);
}

void step(World& world, int ticks) {
    for (int i = 0; i < ticks; ++i) {
        ASSERT_TRUE(world.step().has_value());
    }
}

[[nodiscard]] Vec3 position_of(const World& world, BodyId id) {
    return world.bodies().moving(id).position;
}

// Drives the character at `velocity` every tick (as a controller does) and returns the farthest it got along x.
[[nodiscard]] float drive(World& world, BodyId hero, Vec3 velocity, int ticks) {
    float farthest = position_of(world, hero).x;
    for (int i = 0; i < ticks; ++i) {
        EXPECT_TRUE(world.set_linear_velocity(hero, velocity).has_value());
        EXPECT_TRUE(world.step().has_value());
        farthest = std::max(farthest, position_of(world, hero).x);
    }
    return farthest;
}

TEST(CcdTest, ACharacterDrivenAtTheSpeedCapStopsAtAThinWall) {
    for (const float speed : {5.0F, 20.0F, 60.0F, 150.0F, 256.0F}) {
        SCOPED_TRACE(speed);
        World world;
        (void)add(world, fixed_box("wall", {3.0F, 0.0F, 0.0F}, {wall_half, 3.0F, 3.0F}));
        const BodyId hero = add(world, character({0.0F, 0.0F, 0.0F}));
        EXPECT_LT(drive(world, hero, {speed, 0.0F, 0.0F}, 64), 3.0F);
        EXPECT_NEAR(position_of(world, hero).x, 3.0F - wall_half - radius, 0.05F);
    }
}

TEST(CcdTest, ACharacterFallingAtTheSpeedCapLandsOnAThinFloor) {
    World world;
    (void)add(world, fixed_box("floor", {0.0F, -wall_half, 0.0F}, {5.0F, wall_half, 5.0F}));
    const BodyId hero = add(world, character({0.0F, 6.0F, 0.0F}));
    ASSERT_TRUE(world.set_linear_velocity(hero, {0.0F, -256.0F, 0.0F}).has_value());
    step(world, 64);
    EXPECT_NEAR(position_of(world, hero).y, half_height + radius, 0.05F);
}

TEST(CcdTest, EdgesAndCornersDoNotLetItThrough) {
    // The capsule's side meets the end of a wall (an edge), then its lower cap meets a corner.
    for (const Vec3 start : {Vec3{0.0F, 0.0F, 1.2F}, Vec3{0.0F, 3.2F, 1.2F}}) {
        World world;
        (void)add(world, fixed_box("wall", {3.0F, 0.0F, 0.0F}, {wall_half, 2.5F, 1.0F}));
        const BodyId hero = add(world, character(start));
        ASSERT_TRUE(world.set_linear_velocity(hero, {256.0F, 0.0F, 0.0F}).has_value());
        step(world, 1);
        EXPECT_LT(position_of(world, hero).x, 3.0F) << "start y " << start.y;
    }
}

TEST(CcdTest, WedgesOfThinWallsHoldIt) {
    for (const float degrees : {30.0F, 90.0F}) {
        SCOPED_TRACE(degrees);
        const float half_angle = degrees * 0.5F * 0.0174532925F;
        World world;
        // Two walls from the point (4, 0, 0) opening towards -x.
        for (const float side : {-1.0F, 1.0F}) {
            const Vec3 along{-coresdk_math::cosine(half_angle), 0.0F, side * coresdk_math::sine(half_angle)};
            const Quat turn = coresdk_math::quat_from_axis_angle({0.0F, 1.0F, 0.0F}, side * half_angle);
            (void)add(world, fixed_box(side < 0.0F ? "left" : "right", Vec3{4.0F, 0.0F, 0.0F} + (along * 3.0F),
                                       {3.0F, 2.0F, wall_half}, turn));
        }
        const BodyId hero = add(world, character({0.0F, 0.0F, 0.0F}));
        for (const float speed : {10.0F, 100.0F}) {
            EXPECT_LT(drive(world, hero, {speed, 0.0F, 0.0F}, 64), 4.0F);
        }
    }
}

// The case speculative contacts do not cover: the speed is gained within the tick, from a heavy body's hit.
TEST(CcdTest, AHardShoveDoesNotPushACharacterThroughAThinWallOrFloor) {
    for (const float speed : {50.0F, 100.0F, 200.0F}) {
        SCOPED_TRACE(speed);
        World world;
        (void)add(world, fixed_box("wall", {radius + wall_half + 0.001F, 0.0F, 0.0F}, {wall_half, 3.0F, 3.0F}));
        const BodyId hero = add(world, character({0.0F, 0.0F, 0.0F}));
        const BodyId crate = add(world, cube("crate", {-1.5F, 0.0F, 0.0F}, 2.0F));
        ASSERT_TRUE(world.set_linear_velocity(crate, {speed, 0.0F, 0.0F}).has_value());
        for (int tick = 0; tick < 32; ++tick) {
            step(world, 1);
            ASSERT_LT(position_of(world, hero).x, radius + wall_half) << "tick " << tick;
        }
    }
}

TEST(CcdTest, TheGuardCutsOnlyTheMotionIntoASurface) {
    World world;
    (void)add(world, fixed_box("floor", {0.0F, -wall_half, 0.0F}, {10.0F, wall_half, 10.0F}));
    (void)add(world, fixed_box("wall", {3.0F, 1.0F, 0.0F}, {wall_half, 1.0F, 10.0F}));
    const BodyId hero = add(world, character({0.0F, half_height + radius + 0.015F, 0.0F}));
    const MovingBody& body = world.bodies().moving(hero);
    // Shoved along the floor and slightly into it: it keeps sliding, at most the skin (0.02) deep.
    const Vec3 along = travel_stopped_by_statics(world.bodies(), body, {2.0F, -0.1F, 0.0F});
    EXPECT_NEAR(along.x, 2.0F, 1e-4F);
    EXPECT_GT(along.y, -0.015F - 0.021F);
    // Shoved into the wall at an angle: it stops at it and keeps the motion along it.
    const Vec3 slid = travel_stopped_by_statics(world.bodies(), body, {4.0F, 0.0F, 2.0F});
    EXPECT_LT(slid.x, 3.0F - wall_half - radius + 0.021F);
    EXPECT_GT(slid.x, 2.5F);
    EXPECT_NEAR(slid.z, 2.0F, 1e-4F);
}

TEST(CcdTest, PassingAWallEndCloselyKeepsTheSpeed) {
    World world;
    (void)add(world, fixed_box("wall", {3.0F, 0.0F, -1.0F}, {wall_half, 2.0F, 1.0F}));
    const BodyId hero = add(world, character({0.0F, 0.0F, radius + 0.05F}));
    (void)drive(world, hero, {20.0F, 0.0F, 0.0F}, 32);
    EXPECT_GT(position_of(world, hero).x, 0.95F * 20.0F * 32.0F * tick_seconds);
}

// Not a continuous-collision case, and a known limit: a character put past a thin wall's midline is pushed out
// of the far side.
TEST(CcdTest, ATeleportPastAWallsMiddleComesOutOnTheFarSide) {
    World world;
    (void)add(world, fixed_box("wall", {0.0F, 0.0F, 0.0F}, {wall_half, 3.0F, 3.0F}));
    const BodyId hero = add(world, character({-5.0F, 0.0F, 0.0F}));
    ASSERT_TRUE(world.teleport(hero, {0.02F, 0.0F, 0.0F}).has_value());
    step(world, 64);
    EXPECT_GT(position_of(world, hero).x, radius);
}

}  // namespace
}  // namespace retreat::engine_physics::test
