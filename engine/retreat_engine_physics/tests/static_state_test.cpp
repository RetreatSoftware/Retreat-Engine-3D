// Statics that are switched off (map zone), retired (removed) and released: what still sees them.
#include <gtest/gtest.h>

#include "retreat_engine_physics/query.hpp"
#include "world_scenes.hpp"

namespace {

using namespace retreat::engine_physics;
using namespace retreat::engine_physics::test;

BodyId add(World& world, const BodyDesc& body) {
    const auto id = world.add(body);
    EXPECT_TRUE(id.has_value()) << body.key.text();
    return id.value_or(BodyId{});
}

void run(World& world, int ticks) {
    for (int tick = 0; tick < ticks; ++tick) {
        ASSERT_TRUE(world.step().has_value());
    }
}

bool ray_down_hits(const World& world) {
    const RayCast ray{.origin = {5.0F, 5.0F, 5.0F}, .direction = {0.0F, -1.0F, 0.0F}, .max_distance = 20.0F};
    return cast_ray(world.bodies(), ray).has_value();
}

TEST(StaticState, ADisabledFloorDropsItsSleeperAndAnEnabledOneHoldsItAgain) {
    World world;
    const BodyId floor = add(world, floor_box());
    const BodyId box = add(world, cube("box", {0.0F, 0.5F, 0.0F}, 1.0F));
    run(world, 128);
    ASSERT_TRUE(world.bodies().moving(box).asleep);
    const std::uint64_t awake_hash = world.state_hash();

    ASSERT_TRUE(world.set_disabled(floor, true).has_value());
    EXPECT_FALSE(world.bodies().moving(box).asleep);
    EXPECT_FALSE(ray_down_hits(world));
    // A zone switch does not change what `state.hash` covers.
    EXPECT_EQ(world.state_hash(), awake_hash);
    run(world, 8);
    EXPECT_LT(world.bodies().moving(box).position.y, 0.49F);

    ASSERT_TRUE(world.set_disabled(floor, false).has_value());
    EXPECT_TRUE(ray_down_hits(world));
    run(world, 128);
    EXPECT_GT(world.bodies().moving(box).position.y, 0.0F);
}

TEST(StaticState, ARetiredBodyLeavesTheHashAndKeepsItsKeyUntilReleased) {
    World world;
    const BodyId floor = add(world, floor_box());
    add(world, cube("box", {0.0F, 3.0F, 0.0F}, 1.0F));
    World without;
    add(without, cube("box", {0.0F, 3.0F, 0.0F}, 1.0F));
    const World snapshot = world;

    EXPECT_EQ(world.release(floor).error(), PhysicsError::NotRetired);
    ASSERT_TRUE(world.retire(floor).has_value());
    EXPECT_EQ(world.state_hash(), without.state_hash());
    EXPECT_FALSE(ray_down_hits(world));
    EXPECT_EQ(world.add(floor_box()).error(), PhysicsError::DuplicateKey);

    ASSERT_TRUE(world.release(floor).has_value());
    EXPECT_FALSE(world.bodies().is_live(floor));
    EXPECT_FALSE(world.bodies().find(BodyKey("floor")).has_value());
    const BodyId again = add(world, floor_box());
    EXPECT_TRUE(ray_down_hits(world));
    EXPECT_EQ(world.bodies().rank_of(again), 0U);

    // The copy taken before still has the floor: releasing did not reach into it.
    EXPECT_TRUE(snapshot.bodies().is_live(floor));
    EXPECT_TRUE(ray_down_hits(snapshot));
}

TEST(StaticState, OnlyStaticBodiesHaveIt) {
    World world;
    const BodyId box = add(world, cube("box", {0.0F, 3.0F, 0.0F}, 1.0F));
    EXPECT_EQ(world.set_disabled(box, true).error(), PhysicsError::MovingBody);
    EXPECT_EQ(world.retire(box).error(), PhysicsError::MovingBody);
}

}  // namespace
