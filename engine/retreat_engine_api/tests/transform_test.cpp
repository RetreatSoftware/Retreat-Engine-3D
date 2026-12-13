#include "retreat_engine_api/transform.hpp"

#include <gtest/gtest.h>

namespace {

using retreat::coresdk_math::Quat;
using retreat::coresdk_math::Vec3;
using retreat::engine_api::Entity;
using retreat::engine_api::GlobalTransform;
using retreat::engine_api::Transform;
using retreat::engine_api::World;

TEST(Transform, ChildIsPlacedInItsParentsFrame) {
    World world;
    const Entity parent = world.spawn();
    const Entity child = world.spawn();
    // 90 degrees about +y, twice as large.
    const float half = 0.70710678F;
    world.add<Transform>(parent, Transform{.translation = {10.0F, 0.0F, 0.0F},
                                           .rotation = Quat{0.0F, half, 0.0F, half},
                                           .scale = {2.0F, 2.0F, 2.0F}});
    world.add<Transform>(child, Transform{.translation = {1.0F, 0.0F, 0.0F}});
    world.set_parent(child, parent);
    retreat::engine_api::propagate_transforms(world);
    const Vec3 at = world.get<const GlobalTransform>(child).translation;
    EXPECT_NEAR(at.x, 10.0F, 1e-5F);
    EXPECT_NEAR(at.z, -2.0F, 1e-5F);
}

TEST(Hierarchy, DespawningAParentDespawnsDescendantsAndLeavesTheGrandparent) {
    World world;
    const Entity root = world.spawn();
    const Entity middle = world.spawn();
    const Entity leaf = world.spawn();
    ASSERT_TRUE(world.set_name(leaf, "leaf"));
    world.set_parent(middle, root);
    world.set_parent(leaf, middle);
    EXPECT_EQ(world.parent_of(leaf), middle);
    EXPECT_TRUE(world.despawn(middle));
    EXPECT_FALSE(world.is_alive(leaf));
    EXPECT_TRUE(world.children_of(root).empty());
    EXPECT_TRUE(world.ensure_name_is_free("leaf"));
}

TEST(Hierarchy, ACycleIsRefused) {
    World world;
    const Entity a = world.spawn();
    const Entity b = world.spawn();
    world.set_parent(b, a);
    EXPECT_ANY_THROW(world.set_parent(a, b));
    EXPECT_ANY_THROW(world.set_parent(a, a));
}

}  // namespace
