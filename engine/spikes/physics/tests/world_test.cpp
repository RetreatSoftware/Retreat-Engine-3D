#include <gtest/gtest.h>

#include <cstdio>
#include <print>

#include "retreat_engine_physics_spike/scenes.hpp"

namespace {

using namespace retreat::physics;

void run(World& world, int ticks) {
    for (int i = 0; i < ticks; ++i) {
        world.step();
    }
}

float speed_of(const World& world) {
    float fastest = 0;
    for (const MovingBody& body : world.moving()) {
        if (body.alive) {
            fastest = max_of(fastest, length(body.linear));
        }
    }
    return fastest;
}

float deepest_overlap(const World& world) {
    float deepest = 0;
    for (const Contact& contact : world.contacts()) {
        for (int i = 0; i < contact.count; ++i) {
            deepest = min_of(deepest, contact.points[i].separation);
        }
    }
    return -deepest;
}

TEST(PhysicsBoxes, SettlesAsTheScriptDescribes) {
    BoxesScene scene = physics_boxes_scene();
    run(scene.world, 281);  // the script's two waits
    EXPECT_NEAR(scene.world.position(scene.crate_top).y, 1.25F, 0.01F);
    EXPECT_NEAR(scene.world.position(scene.crate_edge).y, 0.3F, 0.01F);
    EXPECT_GT(scene.world.position(scene.crate_edge).x, 0.7F);
    EXPECT_NEAR(scene.world.position(scene.crate_side).y, 0.2F, 0.01F);
    run(scene.world, 200);
    for (const BodyId id : {scene.crate_top, scene.crate_edge, scene.crate_side}) {
        EXPECT_TRUE(scene.world.body(id).asleep) << scene.world.body(id).name;
    }
}

TEST(Stacking, TenBoxesStandStillAndSleep) {
    World world;
    world.add({.name = "floor",
               .kind = BodyKind::Fixed,
               .shape = Shape::cuboid({5, 0.5F, 5}),
               .shape_offset = {},
               .position = {0, -0.5F, 0},
               .rotation = {}});
    BodyId top = 0;
    for (int i = 0; i < 10; ++i) {
        top = world.add({.name = "box_" + std::to_string(i),
                         .kind = BodyKind::Dynamic,
                         .shape = Shape::cuboid({0.25F, 0.25F, 0.25F}),
                         .shape_offset = {},
                         .position = {0, 0.25F + (0.5F * static_cast<float>(i)), 0},
                         .rotation = {}});
    }
    run(world, 640);
    EXPECT_NEAR(world.position(top).y, 4.75F, 0.05F);
    EXPECT_NEAR(world.position(top).x, 0.0F, 0.02F);
    EXPECT_TRUE(world.body(top).asleep);
}

TEST(Sleeping, ATouchWakesTheWholeStack) {
    World world;
    world.add({.name = "floor",
               .kind = BodyKind::Fixed,
               .shape = Shape::cuboid({5, 0.5F, 5}),
               .shape_offset = {},
               .position = {0, -0.5F, 0},
               .rotation = {}});
    const BodyId low = world.add({.name = "low",
                                  .kind = BodyKind::Dynamic,
                                  .shape = Shape::cuboid({0.25F, 0.25F, 0.25F}),
                                  .shape_offset = {},
                                  .position = {0, 0.25F, 0},
                                  .rotation = {}});
    const BodyId high = world.add({.name = "high",
                                   .kind = BodyKind::Dynamic,
                                   .shape = Shape::cuboid({0.25F, 0.25F, 0.25F}),
                                   .shape_offset = {},
                                   .position = {0, 0.75F, 0},
                                   .rotation = {}});
    run(world, 200);
    ASSERT_TRUE(world.body(low).asleep);
    ASSERT_TRUE(world.body(high).asleep);
    const BodyId ball = world.add({.name = "ball",
                                   .kind = BodyKind::Dynamic,
                                   .shape = Shape::ball(0.2F),
                                   .shape_offset = {},
                                   .position = {-2, 0.25F, 0},
                                   .rotation = {}});
    world.set_velocity(ball, {6, 0, 0});
    run(world, 24);
    EXPECT_FALSE(world.body(high).asleep);
    EXPECT_GT(world.position(low).x, 0.01F);
}

TEST(Sleeping, TeleportingASupportAwayLetsTheRestFall) {
    World world;
    world.add({.name = "floor",
               .kind = BodyKind::Fixed,
               .shape = Shape::cuboid({5, 0.5F, 5}),
               .shape_offset = {},
               .position = {0, -0.5F, 0},
               .rotation = {}});
    const Shape cube = Shape::cuboid({0.25F, 0.25F, 0.25F});
    const BodyId low = world.add({.name = "low",
                                  .kind = BodyKind::Dynamic,
                                  .shape = cube,
                                  .shape_offset = {},
                                  .position = {0, 0.25F, 0},
                                  .rotation = {}});
    const BodyId high = world.add({.name = "high",
                                   .kind = BodyKind::Dynamic,
                                   .shape = cube,
                                   .shape_offset = {},
                                   .position = {0, 0.75F, 0},
                                   .rotation = {}});
    run(world, 200);
    ASSERT_TRUE(world.body(high).asleep);
    world.teleport(low, {3, 0.25F, 0});
    run(world, 64);
    EXPECT_NEAR(world.position(high).y, 0.25F, 0.02F);
    world.remove(low);
    world.remove(low);  // a second removal changes nothing
    const BodyId first = world.add({.name = "a",
                                    .kind = BodyKind::Dynamic,
                                    .shape = cube,
                                    .shape_offset = {},
                                    .position = {2, 1, 0},
                                    .rotation = {}});
    const BodyId second = world.add({.name = "b",
                                     .kind = BodyKind::Dynamic,
                                     .shape = cube,
                                     .shape_offset = {},
                                     .position = {-2, 1, 0},
                                     .rotation = {}});
    EXPECT_NE(first, second);
}

// A character walking over a step and up a ramp among rolling and lying capsules: the code the box
// scenes do not reach (capsules, rotated statics, casts, stepping, trig).
std::uint64_t capsule_walk_hash() {
    World world;
    world.add({.name = "floor",
               .kind = BodyKind::Fixed,
               .shape = Shape::cuboid({20, 0.5F, 5}),
               .shape_offset = {},
               .position = {0, -0.5F, 0},
               .rotation = {}});
    world.add({.name = "step",
               .kind = BodyKind::Fixed,
               .shape = Shape::cuboid({0.5F, 0.1F, 2}),
               .shape_offset = {},
               .position = {3, 0.1F, 0},
               .rotation = {}});
    world.add({.name = "ramp",
               .kind = BodyKind::Fixed,
               .shape = Shape::cuboid({3, 0.1F, 2}),
               .shape_offset = {},
               .position = {8, 1, 0},
               .rotation = quat_from_axis_angle({0, 0, 1}, 0.4F)});
    for (int i = 0; i < 6; ++i) {
        const float x = -4.0F + (0.35F * static_cast<float>(i));
        world.add({.name = "capsule_" + std::to_string(i),
                   .kind = BodyKind::Dynamic,
                   .shape = Shape::capsule(0.3F, 0.15F),
                   .shape_offset = {},
                   .position = {x, 0.8F + (0.4F * static_cast<float>(i)), 0.1F * static_cast<float>(i % 3)},
                   .rotation = quat_from_axis_angle({1, 0, 0}, 0.3F * static_cast<float>(i))});
    }
    const BodyId walker = world.add({.name = "walker",
                                     .kind = BodyKind::Character,
                                     .shape = Shape::capsule(0.6F, 0.3F),
                                     .shape_offset = {},
                                     .position = {0, 0.92F, 0},
                                     .rotation = {}});
    world.set_stepping(walker, {.max_step_height = 0.3F, .min_ground_normal_y = cosine(0.8726646F)});
    for (int i = 0; i < 300; ++i) {
        const MovingBody& body = world.body(walker);
        const float fall = body.ground.grounded ? 0.0F : body.linear.y + (gravity_y * tick_seconds);
        world.set_velocity(walker, {i < 40 ? 0.0F : 2.5F, fall, 0});
        world.step_character(walker);
        world.step();
    }
    EXPECT_GT(world.position(walker).x, 5.0F);  // over the step and onto the ramp
    EXPECT_GT(world.position(walker).y, 1.2F);
    return world.full_hash();
}

TEST(Determinism, CapsulesAndSteppingAreTheSameOnEveryTarget) {
    EXPECT_EQ(capsule_walk_hash(), 14351636387412309518ULL);
}

TEST(BoxRain, TwoHundredBoxesComeToRestWithoutPassingThroughOrExploding) {
    World world = box_rain_scene(200, false);
    float highest_speed = 0;
    for (int i = 0; i < 1000; ++i) {
        world.step();
        highest_speed = max_of(highest_speed, speed_of(world));
    }
    EXPECT_LT(highest_speed, 12.0F);  // falling about 3 m; anything faster is an explosion
    EXPECT_LT(speed_of(world), 0.1F);
    EXPECT_LT(deepest_overlap(world), 0.03F);
    for (BodyId id = 0; id < world.moving().size(); ++id) {
        const Vec3 p = world.position(id);
        const float half = world.body(id).shape.half.y;
        EXPECT_GT(p.y, half - 0.03F) << world.body(id).name;
        EXPECT_LT(std::fabs(p.x), 6.0F) << world.body(id).name;
        EXPECT_LT(std::fabs(p.z), 6.0F) << world.body(id).name;
    }
    run(world, 600);
    int awake = 0;
    for (const MovingBody& body : world.moving()) {
        awake += body.asleep ? 0 : 1;
    }
    EXPECT_EQ(awake, 0);
}

TEST(Tunnelling, AFastBoxStopsAtAThinWall) {
    for (const float speed : {20.0F, 60.0F, 150.0F}) {
        World world;
        world.add({.name = "wall",
                   .kind = BodyKind::Fixed,
                   .shape = Shape::cuboid({0.05F, 2, 2}),
                   .shape_offset = {},
                   .position = {5, 0, 0},
                   .rotation = {}});
        const BodyId bullet = world.add({.name = "bullet",
                                         .kind = BodyKind::Dynamic,
                                         .shape = Shape::cuboid({0.1F, 0.1F, 0.1F}),
                                         .shape_offset = {},
                                         .position = {0, 0, 0},
                                         .rotation = {}});
        world.set_velocity(bullet, {speed, 0, 0});
        run(world, 64);
        EXPECT_LT(world.position(bullet).x, 4.9F) << speed;
    }
}

// The same numbers on native-debug, native-release and web-dev: a difference between the
// targets (or an unintended change of behaviour) changes them.
TEST(Determinism, HashAfter1000TicksIsTheSameOnEveryTarget) {
    World world = box_rain_scene(60, true);
    BoxesScene scene = physics_boxes_scene();
    run(world, 1000);
    run(scene.world, 1000);
    std::println("rain {:016x} {:016x} boxes {:016x}", static_cast<unsigned long long>(world.state_hash()),
                 static_cast<unsigned long long>(world.full_hash()),
                 static_cast<unsigned long long>(scene.world.state_hash()));
    EXPECT_EQ(world.state_hash(), 0xc3c87e7a18c41c69ULL);
    EXPECT_EQ(world.full_hash(), 0xc1efe4270ae843bbULL);
    EXPECT_EQ(scene.world.state_hash(), 0xc20bc6936014251bULL);
}

TEST(Snapshot, RestoreAndRerunGivesTheSameBits) {
    World world = box_rain_scene(60, true);
    run(world, 40);  // mid-collision
    const World snapshot = world;
    const std::uint64_t at_snapshot = world.full_hash();
    run(world, 200);
    const std::uint64_t first = world.full_hash();
    world.remove(0);
    world.add({.name = "late",
               .kind = BodyKind::Dynamic,
               .shape = Shape::ball(0.2F),
               .shape_offset = {},
               .position = {0, 3, 0},
               .rotation = {}});
    run(world, 10);
    world = snapshot;
    EXPECT_EQ(world.full_hash(), at_snapshot);
    run(world, 200);
    EXPECT_EQ(world.full_hash(), first);
}

}  // namespace
