// Entities and components. No Rust test covers these (Bevy's own did); the rules are in world.hpp.
#include "retreat_engine_api/world.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using retreat::engine_api::Entity;
using retreat::engine_api::FatalError;
using retreat::engine_api::World;

struct Health {
    int points = 0;
};
struct Marker {};  // an empty tag component

TEST(World, a_spawned_entity_is_alive_until_despawned) {
    World world;
    const Entity entity = world.spawn();
    EXPECT_TRUE(world.is_alive(entity));
    EXPECT_EQ(world.entity_count(), 1U);
    EXPECT_TRUE(world.despawn(entity));
    EXPECT_FALSE(world.is_alive(entity));
    EXPECT_FALSE(world.despawn(entity));
    EXPECT_FALSE(world.is_alive(Entity{}));
}

TEST(World, a_recycled_slot_does_not_revive_an_old_handle) {
    World world;
    const Entity first = world.spawn();
    ASSERT_TRUE(world.despawn(first));
    const Entity second = world.spawn();
    EXPECT_FALSE(world.is_alive(first));
    EXPECT_TRUE(world.is_alive(second));
    EXPECT_NE(first, second);
}

TEST(World, components_are_added_replaced_read_and_removed) {
    World world;
    const Entity entity = world.spawn();
    EXPECT_FALSE(world.has<Health>(entity));
    EXPECT_EQ(world.try_get<Health>(entity), nullptr);
    world.add<Health>(entity, 5);
    EXPECT_EQ(world.get<Health>(entity).points, 5);
    world.add<Health>(entity, 9);
    EXPECT_EQ(world.get<const Health>(entity).points, 9);
    world.get<Health>(entity).points = 3;
    EXPECT_EQ(world.try_get<Health>(entity)->points, 3);
    EXPECT_TRUE(world.remove<Health>(entity));
    EXPECT_FALSE(world.remove<Health>(entity));
    EXPECT_FALSE(world.has<Health>(entity));
}

TEST(World, tag_components_can_be_added_and_tested) {
    World world;
    const Entity entity = world.spawn();
    world.add<Marker>(entity);
    EXPECT_TRUE(world.has<Marker>(entity));
}

TEST(World, a_missing_component_is_a_fatal_error_that_names_entity_and_type) {
    World world;
    const Entity entity = world.spawn_named("probe").value();
    try {
        static_cast<void>(world.get<Health>(entity));
        FAIL() << "get must throw";
    } catch (const FatalError& error) {
        const std::string message = error.what();
        EXPECT_NE(message.find("`probe`"), std::string::npos) << message;
        EXPECT_NE(message.find("Health"), std::string::npos) << message;
    }
}

TEST(World, adding_to_a_despawned_entity_is_fatal) {
    World world;
    const Entity entity = world.spawn();
    ASSERT_TRUE(world.despawn(entity));
    EXPECT_THROW(world.add<Health>(entity, 1), FatalError);
}

TEST(World, despawning_removes_the_entity_from_iteration) {
    World world;
    const Entity kept = world.spawn();
    const Entity gone = world.spawn();
    world.add<Health>(kept, 1);
    world.add<Health>(gone, 2);
    ASSERT_TRUE(world.despawn(gone));
    int total = 0;
    world.for_each_unordered<Health>([&total](Entity, Health& health) { total += health.points; });
    EXPECT_EQ(total, 1);
    EXPECT_EQ(world.count<Health>(), 1U);
}

}  // namespace
