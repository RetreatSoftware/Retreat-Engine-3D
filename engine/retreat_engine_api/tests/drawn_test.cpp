#include "retreat_engine_api/drawn.hpp"

#include <gtest/gtest.h>

namespace retreat::engine_api {
namespace {

TEST(IsDrawn, a_hidden_parent_hides_its_children) {
    World world;
    const Entity parent = world.spawn();
    const Entity child = world.spawn();
    world.set_parent(child, parent);
    DrawnCache first;
    EXPECT_TRUE(is_drawn(world, child, first));
    world.add<HiddenByPrefab>(parent);
    DrawnCache second;
    EXPECT_FALSE(is_drawn(world, child, second));
    EXPECT_FALSE(is_drawn(world, parent, second));
    world.remove<HiddenByPrefab>(parent);
    world.add<HiddenByMapZone>(child);
    DrawnCache third;
    EXPECT_TRUE(is_drawn(world, parent, third));
    EXPECT_FALSE(is_drawn(world, child, third));
}

}  // namespace
}  // namespace retreat::engine_api
