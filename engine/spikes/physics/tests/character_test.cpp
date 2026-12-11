#include <gtest/gtest.h>

#include <numbers>

#include "retreat_engine_physics_spike/world.hpp"

namespace {

using namespace retreat::physics;

constexpr float half_height = 0.6F;
constexpr float radius = 0.3F;
constexpr float standing = half_height + radius;

struct Walk {
    World world;
    BodyId walker = 0;
    Walk() {
        world.add({.name = "floor",
                   .kind = BodyKind::Fixed,
                   .shape = Shape::cuboid({20, 0.5F, 5}),
                   .shape_offset = {},
                   .position = {0, -0.5F, 0},
                   .rotation = {}});
        walker = world.add({.name = "walker",
                            .kind = BodyKind::Character,
                            .shape = Shape::capsule(half_height, radius),
                            .shape_offset = {},
                            .position = {0, standing + 0.01F, 0},
                            .rotation = {}});
        world.set_stepping(walker, {.max_step_height = 0.3F, .min_ground_normal_y = cosine(0.8726646F)});  // 50 degrees
    }
    // The controller's job: the wanted speed, and its own gravity while in the air.
    void walk(float speed, int ticks) {
        for (int i = 0; i < ticks; ++i) {
            const MovingBody& body = world.body(walker);
            const float fall = body.ground.grounded ? 0.0F : body.linear.y + (gravity_y * tick_seconds);
            world.set_velocity(walker, {speed, fall, 0});
            world.step_character(walker);
            world.step();
        }
    }
};

TEST(Character, LandsAndStandsStill) {
    Walk t;
    t.walk(0, 64);
    EXPECT_TRUE(t.world.body(t.walker).ground.grounded);
    EXPECT_NEAR(t.world.position(t.walker).y, standing, 0.025F);
}

TEST(Character, WalksUpAStep) {
    Walk t;
    t.world.add({.name = "step",
                 .kind = BodyKind::Fixed,
                 .shape = Shape::cuboid({2, 0.125F, 2}),
                 .shape_offset = {},
                 .position = {4, 0.125F, 0},
                 .rotation = {}});
    t.walk(0, 32);
    t.walk(3, 80);
    EXPECT_GT(t.world.position(t.walker).x, 2.5F);
    EXPECT_NEAR(t.world.position(t.walker).y, standing + 0.25F, 0.03F);
    EXPECT_TRUE(t.world.body(t.walker).ground.grounded);
}

TEST(Character, DoesNotClimbAHighLedge) {
    Walk t;
    t.world.add({.name = "ledge",
                 .kind = BodyKind::Fixed,
                 .shape = Shape::cuboid({2, 0.4F, 2}),
                 .shape_offset = {},
                 .position = {4, 0.4F, 0},
                 .rotation = {}});
    t.walk(0, 32);
    t.walk(3, 128);
    EXPECT_GT(t.world.position(t.walker).x, 1.4F);
    EXPECT_LT(t.world.position(t.walker).x, 2.0F);
    EXPECT_NEAR(t.world.position(t.walker).y, standing, 0.03F);
}

TEST(Character, WalksUpAGentleSlopeAndStopsAtASteepOne) {
    for (const float degrees : {30.0F, 70.0F}) {
        Walk t;
        // A slab turned about z so that it rises towards +x, its low edge near x = 2.
        const float angle = degrees * std::numbers::pi_v<float> / 180.0F;
        const Quat tilt = quat_from_axis_angle({0, 0, 1}, angle);
        const Vec3 along = rotate(tilt, {3, 0, 0});
        const Vec3 up = rotate(tilt, {0, 0.1F, 0});
        t.world.add({.name = "ramp",
                     .kind = BodyKind::Fixed,
                     .shape = Shape::cuboid({3, 0.1F, 2}),
                     .shape_offset = {},
                     .position = Vec3{2, 0, 0} + along - up,
                     .rotation = tilt});
        t.walk(0, 32);
        t.walk(3, 96);
        const Vec3 p = t.world.position(t.walker);
        if (degrees < 50.0F) {
            EXPECT_GT(p.y, standing + 0.8F);
            EXPECT_GT(p.x, 3.5F);
        } else {
            EXPECT_LT(p.y, standing + 0.2F);
            EXPECT_GT(p.x, 1.4F);
            EXPECT_LT(p.x, 2.3F);
        }
    }
}

}  // namespace
