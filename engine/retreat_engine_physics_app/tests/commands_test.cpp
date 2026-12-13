// The physics commands: the flow of `scripts/verify/cpp_casts.cmds` in small, the messages of a failing assert
// and the Rust tests of `physics_commands.rs`.
#include <gtest/gtest.h>

#include <cmath>
#include <string>

#include "harness.hpp"

namespace retreat::engine_physics_app::test {
namespace {

bool says(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

TEST(PhysicsCommands, ABoxFallsAndComesToRestOnTheGround) {
    Harness h;
    h.ground();
    h.ok("physics.spawn_box crate 0 3 0 1");
    h.ticks(1);
    // The body starts at its spawn point, not the origin.
    EXPECT_NEAR(h.position("crate").y, 3.0F, 0.01F);
    h.ticks(256);
    const Vec3 settled = h.position("crate");
    EXPECT_NEAR(settled.y, 0.5F, 0.02F);
    h.ticks(64);
    EXPECT_LT(coresdk_math::length(h.position("crate") - settled), 1e-4F);
}

TEST(PhysicsCommands, TheSameLinesGiveTheSameHashAndAnotherStartAnotherOne) {
    const auto play = [](const char* y) {
        Harness h;
        h.ground();
        h.ok(std::string("physics.spawn_box a 0 ") + y + " 0 1");
        h.ok("physics.spawn_box b 0.3 5 0.2 0.8");
        h.ticks(120);
        return h.hash();
    };
    EXPECT_EQ(play("3"), play("3"));
    EXPECT_NE(play("3"), play("3.5"));
}

TEST(PhysicsCommands, AssertStateHashSaysBothValuesAndTheBodyCount) {
    Harness h;
    h.ground();
    h.ok("physics.spawn_box a 0 3 0 1");
    h.ticks(1);
    const std::string failure = h.run("assert.state_hash 0x0000000000000001");
    EXPECT_TRUE(says(failure, "state hash is 0x")) << failure;
    EXPECT_TRUE(says(failure, "expected 0x0000000000000001 (2 rigid bodies)")) << failure;
    h.ok("state.hash");
    EXPECT_TRUE(says(h.log(), "state.hash = 0x")) << h.log();
}

TEST(PhysicsCommands, ResetRemovesSpawnedBoxesAndTheirNamesCanBeUsedAgain) {
    Harness h;
    h.ok("physics.spawn_box a 0 3 0 1");
    h.ticks(2);
    h.ok("physics.reset");
    h.ticks(1);
    EXPECT_EQ(compute_state_hash(h.world()).bodies, 0U);
    h.ok("physics.spawn_box a 0 3 0 1");
    h.ticks(1);
    EXPECT_EQ(compute_state_hash(h.world()).bodies, 1U);
}

TEST(PhysicsCommands, ABodyWithoutANameFailsLoudly) {
    Harness h;
    const auto entity = h.world().spawn();
    h.world().add<engine_api::PhysicsBody>(entity, engine_api::PhysicsBody::dynamic_cube(1.0F));
    h.ticks(3);
    EXPECT_TRUE(says(h.log(), "has a PhysicsBody but no Name")) << h.log();
    EXPECT_FALSE(h.world().has<PhysicsLink>(entity));
}

TEST(PhysicsCommands, CastsSeeSpawnedRemovedAndIntangibleBodies) {
    Harness h;
    h.ok("physics.spawn_wall near 3 1 0 0.2 2 2");
    h.ok("physics.spawn_wall far 900 1 -700 0.2 2 2");
    h.ticks(1);
    h.ok("assert.ray_hit near 2.9 0 1 0 1 0 0 10");
    h.ok("assert.ray_hit far 2.9 897 1 -700 1 0 0 10");
    h.ok("assert.ball_cast_hit near 2.7 0.2 0 1 0 1 0 0 10");
    h.ok("physics.spawn_wall late 1.5 1 0 0.2 2 2");
    h.ticks(1);
    h.ok("assert.ray_hit late 1.4 0 1 0 1 0 0 10");
    h.ok("physics.remove late");
    h.ticks(1);
    h.ok("assert.ray_hit near 2.9 0 1 0 1 0 0 10");
    h.ok("physics.set_intangible near 1");
    h.ok("assert.ray_miss 0 1 0 1 0 0 10");
    h.ok("physics.set_intangible near 0");
    h.ok("assert.ray_hit near 2.9 0 1 0 1 0 0 10");
}

TEST(PhysicsCommands, ASwingTouchesWhatItsArcReaches) {
    Harness h;
    h.ok("physics.spawn_character target -3.5 0.9 5 0.5 0.4");
    h.ok("physics.spawn_character side -5 0.9 3.5 0.5 0.4");
    h.ok("physics.spawn_wall screen 4 1.5 5 0.2 3 3");
    h.ok("physics.spawn_character hidden 5 0.9 5 0.5 0.4");
    h.ticks(1);
    h.ok("assert.arc_hits target -5 1 5 1 0 0 0 2 0.2 1");
    h.ok("assert.arc_hits side,target -5 1 5 1 0 0 180 2 0.2 9");
    h.ok("assert.arc_hits none -5 1 5 1 0 0 0 0.5 0.2 1");
    h.ok("assert.arc_hits screen 2 1 5 1 0 0 0 4 0.2 1");
}

TEST(PhysicsCommands, ACharacterKeepsTheVelocityItIsGiven) {
    Harness h;
    h.ok("physics.spawn_character floater 0 4 -2 0.5 0.4");
    h.ok("physics.set_velocity floater 0 0.5 0");
    h.ticks(20);
    h.ok("assert.velocity floater 0 0.5 0 0.001");
}

TEST(PhysicsCommands, PushAddsAVelocityOnceTheBodyExists) {
    Harness h;
    h.ground();
    h.ok("physics.spawn_box crate 0 0.5 0 1");
    EXPECT_TRUE(says(h.run("physics.push crate 1 0 0"), "has no physics body yet"));
    h.ticks(1);
    h.ok("physics.push crate 2 0 0");
    h.ok("assert.velocity crate 2 0 0 0.2");
    EXPECT_TRUE(says(h.run("physics.push ground 1 0 0"), "`ground` is a fixed body and cannot be pushed"));
}

TEST(PhysicsCommands, NavPathGoesAroundAWallAndFindsNoneIntoOne) {
    Harness h;
    h.ground();
    h.ok("physics.spawn_wall divider 0 1.5 -2 1 3 16");
    h.ticks(1);
    h.ok("nav.path 0 0.5 0.4 -5 -5 5 -5");
    EXPECT_TRUE(says(h.log(), "nav-path (")) << h.log();
    h.ok("assert.nav_no_path 0 0.5 0.4 -5 -5 0 -5");
    EXPECT_TRUE(says(h.run("nav.path 0 0.5 0.4 -5 -5 0 -5"), "no path"));
}

TEST(PhysicsCommands, FailuresSayWhatWasFound) {
    Harness h;
    h.ok("physics.spawn_box crate 0 1 0 1");
    EXPECT_TRUE(
        says(h.run("physics.spawn_box crate 0 3 0 1"), "an entity is already named `crate`; choose another name"));
    EXPECT_TRUE(says(h.run("physics.spawn_box flat 0 3 0 0"), "<size> must be greater than 0, got 0"));
    h.ticks(1);
    EXPECT_TRUE(
        says(h.run("assert.ray_hit crate 9 -5 1 0 1 0 0 10"), "the cast hit `crate` at 4.5, expected `crate` at 9"));
    EXPECT_TRUE(says(h.run("assert.ray_miss -5 1 0 1 0 0 10"), "the ray hit `crate` at 4.5, expected nothing"));
    EXPECT_TRUE(says(h.run("physics.set_intangible nobody 1"), "no entity is named `nobody`"));
    EXPECT_TRUE(says(h.run("assert.grounded crate true"), "`crate` has no CharacterStepping"));
    EXPECT_TRUE(says(h.run("physics.set_stepping crate 0.3 90"), "the step height is at least 0"));
}

}  // namespace
}  // namespace retreat::engine_physics_app::test
