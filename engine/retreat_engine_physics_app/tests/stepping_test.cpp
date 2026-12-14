// Character stepping (Rust `character_stepping.rs` and the flow of `stairs.cmds`).
#include "../src/stepping.hpp"

#include <gtest/gtest.h>

#include <string>

#include "harness.hpp"
#include "retreat_engine_api/character_motion.hpp"

namespace retreat::engine_physics_app::test {
namespace {

TEST(Stepping, VelocityFollowsTheSurfaceAtTheSameHorizontalSpeed) {
    EXPECT_EQ(along_surface({3.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}), (Vec3{3.0F, 0.0F, 0.0F}));
    // A 45 degree slope that rises towards +x.
    const Vec3 normal = coresdk_math::normalize_or({-1.0F, 1.0F, 0.0F}, {});
    EXPECT_LT(coresdk_math::length(along_surface({3.0F, 0.0F, 0.0F}, normal) - Vec3{3.0F, 3.0F, 0.0F}), 1e-5F);
    EXPECT_TRUE(is_walkable(normal, 50.0F));
    EXPECT_FALSE(is_walkable(normal, 40.0F));
}

// Walks the hero along x at 4 units a second for `ticks`.
void walk(Harness& h, float speed, int ticks) {
    for (int i = 0; i < ticks; ++i) {
        const float fall = h.world().get<engine_api::CharacterGround>(h.named("hero")).grounded
                               ? 0.0F
                               : h.world().get<engine_api::PhysicsVelocity>(h.named("hero")).linear.y - (19.6F / 64.0F);
        h.ok("physics.set_velocity hero " + std::to_string(speed) + " " + std::to_string(fall) + " 0");
        h.ticks(1);
    }
}

void hero_on_the_ground(Harness& h, float x) {
    h.ground();
    h.ok("physics.spawn_character hero " + std::to_string(x) + " 0.91 0 0.5 0.4");
    h.ok("physics.set_stepping hero 0.35 45");
    h.ticks(10);
    h.ok("assert.grounded hero true");
}

TEST(Stepping, ACharacterClimbsAStaircaseAndWalksBackDownOnTheGround) {
    Harness h;
    h.ok("physics.spawn_wall step_1 0.25 0.1 0 0.5 0.2 2");
    h.ok("physics.spawn_wall step_2 0.75 0.2 0 0.5 0.4 2");
    h.ok("physics.spawn_wall step_3 1.25 0.3 0 0.5 0.6 2");
    h.ok("physics.spawn_wall platform 2.5 0.4 0 2 0.8 2");
    hero_on_the_ground(h, -1.5F);
    walk(h, 4.0F, 70);
    walk(h, 0.0F, 5);
    h.ok("assert.grounded hero true");
    EXPECT_NEAR(h.position("hero").y, 0.8F + 0.9F, 0.05F);
    walk(h, -4.0F, 70);
    walk(h, 0.0F, 5);
    h.ok("assert.grounded hero true");
    EXPECT_NEAR(h.position("hero").y, 0.9F, 0.05F);
}

TEST(Stepping, ALedgeHigherThanAStepStopsTheCharacter) {
    Harness h;
    h.ok("physics.spawn_wall ledge 3 0.4 0 2 0.8 2");
    hero_on_the_ground(h, 0.0F);
    walk(h, 4.0F, 64);
    EXPECT_NEAR(h.position("hero").y, 0.9F, 0.05F);
    EXPECT_LT(h.position("hero").x, 1.65F);
}

TEST(Stepping, ARampIsWalkedAndASteepOneIsNot) {
    for (const bool steep : {false, true}) {
        Harness h;
        h.ok(std::string("physics.spawn_ramp ramp 2 0.55 0 4 0.2 2 ") + (steep ? "60" : "25"));
        hero_on_the_ground(h, -2.0F);
        walk(h, 4.0F, 55);
        if (steep) {
            EXPECT_LT(h.position("hero").y, 1.1F);
        } else {
            EXPECT_GT(h.position("hero").y, 1.3F);
            h.ok("assert.grounded hero true");
        }
    }
}

}  // namespace
}  // namespace retreat::engine_physics_app::test

namespace retreat::engine_physics_app::test {
namespace {

// The same bits on every preset (native and wasm, debug and release): boxes colliding, a character climbing a step,
// a teleport, a retirement. Re-record only for an intended change to the simulation, with the reason.
// Re-recorded in N3: CharacterStepping, CharacterGround and Intangible are replicated values, which the hash
// includes (as Rust's state.hash does).
TEST(Determinism, TheSceneHashIsTheSameOnEveryPreset) {
    Harness h;
    h.ok("physics.spawn_wall step_1 0.25 0.1 0 0.5 0.2 2");
    h.ok("physics.spawn_ramp ramp 4 0.55 4 4 0.2 2 25");
    hero_on_the_ground(h, -1.5F);
    h.ok("physics.spawn_box a 0 3 3 1");
    h.ok("physics.spawn_box b 0.3 5 3.2 0.8");
    h.ok("physics.spawn_character ball_of_a_man 3 2 4 0.5 0.4");
    h.ok("physics.set_velocity ball_of_a_man 1 0 0.5");
    walk(h, 4.0F, 50);
    h.ok("physics.teleport hero -3 0.91 0");
    h.ok("physics.remove b");
    walk(h, 0.0F, 100);
    EXPECT_EQ(h.hash(), 0xbf638ed63ea8f775ULL);
}

}  // namespace
}  // namespace retreat::engine_physics_app::test
