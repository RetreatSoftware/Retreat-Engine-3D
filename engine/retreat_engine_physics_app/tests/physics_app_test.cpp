// Entities and their bodies: name order, map zones (Rust `map_zones.rs`), teleport and motion requests.
#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

#include "harness.hpp"
#include "retreat_engine_api/map_zones.hpp"
#include "retreat_engine_api/physics_queries.hpp"

namespace retreat::engine_physics_app::test {
namespace {

using engine_api::PhysicsBody;
using engine_api::PhysicsBodyKind;
using engine_api::PhysicsShape;
using engine_api::Transform;

engine_api::Entity spawn(Harness& h, const std::string& name, PhysicsBody body, Vec3 position,
                         const char* zone = nullptr) {
    const auto entity = h.world().spawn_named(name);
    EXPECT_TRUE(entity.has_value()) << name;
    h.world().add<PhysicsBody>(*entity, body);
    h.world().add<Transform>(*entity, Transform{.translation = position});
    if (zone != nullptr) {
        h.world().add<engine_api::MapZone>(*entity, engine_api::MapZone{.zone = zone});
    }
    return *entity;
}

PhysicsBody floor_body() {
    return {.kind = PhysicsBodyKind::Fixed, .shape = PhysicsShape::cuboid({10.0F, 0.5F, 10.0F})};
}

PhysicsBody ball_body() {
    return {.kind = PhysicsBodyKind::Dynamic, .shape = PhysicsShape::ball(0.5F)};
}

void set_zones(Harness& h, std::set<std::string, std::less<>> zones) {
    h.world().resource<engine_api::ActiveMapZones>().only = std::move(zones);
}

std::string ray_down(Harness& h, float x) {
    const auto hit = engine_api::cast_ray(
        h.world(), {.origin = {x, 5.0F, 3.0F}, .direction = {0.0F, -1.0F, 0.0F}, .max_distance = 20.0F});
    return hit ? hit->name : std::string();
}

void two_floors(Harness& h) {
    spawn(h, "floor_a", floor_body(), {0.0F, -0.5F, 0.0F}, "a");
    spawn(h, "floor_b", floor_body(), {100.0F, -0.5F, 0.0F}, "b");
    h.ticks(1);
}

TEST(PhysicsApp, BodiesAreTheSameWhateverOrderTheirEntitiesWereMadeIn) {
    const auto play = [](const std::vector<std::string>& names) {
        Harness h;
        h.ground();
        for (const std::string& name : names) {
            const float x = static_cast<float>(name[0] - 'a') * 0.45F;
            spawn(h, name, ball_body(), {x, 3.0F + x, 0.0F});
        }
        h.ticks(90);
        return h.hash();
    };
    EXPECT_EQ(play({"a", "b", "c"}), play({"c", "a", "b"}));
}

TEST(PhysicsApp, APieceOfAnInactiveZoneIsOutOfPhysicsAndCastsAndComesBack) {
    Harness h;
    two_floors(h);
    const auto floor_a = h.named("floor_a");
    const auto floor_b = h.named("floor_b");
    EXPECT_EQ(ray_down(h, 100.0F), "floor_b");
    set_zones(h, {"a"});
    h.ticks(1);
    EXPECT_TRUE(h.world().has<engine_api::OutOfPhysics>(floor_b));
    EXPECT_TRUE(h.world().has<engine_api::HiddenByMapZone>(floor_b));
    EXPECT_EQ(ray_down(h, 100.0F), "");
    EXPECT_EQ(ray_down(h, 0.0F), "floor_a");
    set_zones(h, {"b"});
    h.ticks(1);
    EXPECT_FALSE(h.world().has<engine_api::OutOfPhysics>(floor_b));
    EXPECT_TRUE(h.world().has<engine_api::OutOfPhysics>(floor_a));
    EXPECT_EQ(ray_down(h, 100.0F), "floor_b");
    EXPECT_EQ(ray_down(h, 0.0F), "");
}

TEST(PhysicsApp, UntaggedPiecesAreNeverSwitchedOff) {
    Harness h;
    h.ground();
    h.ticks(1);
    set_zones(h, {});
    h.ticks(1);
    EXPECT_EQ(ray_down(h, 0.0F), "ground");
}

TEST(PhysicsApp, ABallTeleportedIntoAZoneTurnedOnInTheSameTickRestsOnItsFloor) {
    Harness h;
    two_floors(h);
    set_zones(h, {"a"});
    const auto ball = spawn(h, "ball", ball_body(), {0.0F, 0.5F, 0.0F});
    h.ticks(30);
    set_zones(h, {"b"});
    h.world().add<engine_api::PhysicsTeleport>(ball, engine_api::PhysicsTeleport{.position = {100.0F, 0.5F, 0.0F}});
    float lowest = 1000.0F;
    for (int i = 0; i < 120; ++i) {
        h.ticks(1);
        lowest = std::min(lowest, h.position("ball").y);
    }
    EXPECT_NEAR(h.position("ball").x, 100.0F, 0.01F);
    EXPECT_NEAR(h.position("ball").y, 0.5F, 0.02F);
    EXPECT_GT(lowest, 0.45F);
}

TEST(PhysicsApp, TurningAZoneOffDropsWhatRestedOnIt) {
    Harness h;
    two_floors(h);
    spawn(h, "ball", ball_body(), {100.0F, 0.5F, 0.0F});
    h.ticks(90);
    set_zones(h, {"a"});
    h.ticks(60);
    EXPECT_LT(h.position("ball").y, -1.0F);
}

TEST(PhysicsApp, AMotionRequestWaitsForTheBodyAndSetIsAppliedBeforeChange) {
    Harness h;
    const auto ball = spawn(h, "ball", ball_body(), {0.0F, 30.0F, 0.0F});
    h.world().add<engine_api::PhysicsVelocitySet>(ball, engine_api::PhysicsVelocitySet{.value = {3.0F, 0.0F, 0.0F}});
    h.world().add<engine_api::PhysicsVelocityChange>(ball,
                                                     engine_api::PhysicsVelocityChange{.value = {0.0F, 0.0F, 2.0F}});
    h.ticks(1);
    const auto& velocity = h.world().get<engine_api::PhysicsVelocity>(ball).linear;
    EXPECT_NEAR(velocity.x, 3.0F, 1e-4F);
    EXPECT_NEAR(velocity.z, 2.0F, 1e-4F);
    EXPECT_FALSE(h.world().has<engine_api::PhysicsVelocitySet>(ball));
}

TEST(PhysicsApp, ADespawnedEntityTakesItsBodyAlong) {
    Harness h;
    h.ground();
    h.ticks(1);
    h.world().despawn(h.named("ground"));
    h.ticks(1);
    EXPECT_EQ(compute_state_hash(h.world()).bodies, 0U);
    EXPECT_EQ(ray_down(h, 0.0F), "");
    h.ground();
    h.ticks(1);
    EXPECT_EQ(ray_down(h, 0.0F), "ground");
}

// The lifecycle skips its name-ordered pass when nothing wants a body (2000 fixed bodies cost 39 ms a tick): a body
// that is wanted later is still made, and one whose description is removed is still dropped.
TEST(PhysicsApp, ABodyAddedAfterManyQuietTicksIsMadeAndOneWhoseDescriptionIsRemovedIsDropped) {
    Harness h;
    h.ground();
    h.ticks(20);
    EXPECT_EQ(compute_state_hash(h.world()).bodies, 1U);
    h.ok("physics.spawn_box late_box 0 3 0 1");
    h.ok("physics.spawn_box early_box 4 3 0 1");
    h.ticks(1);
    EXPECT_EQ(compute_state_hash(h.world()).bodies, 3U);
    h.world().remove<engine_api::PhysicsBody>(h.named("late_box"));
    h.ticks(1);
    EXPECT_EQ(compute_state_hash(h.world()).bodies, 2U);
}

}  // namespace
}  // namespace retreat::engine_physics_app::test
