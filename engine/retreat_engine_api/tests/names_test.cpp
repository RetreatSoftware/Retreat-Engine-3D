// Ports of the Rust rules in entity_names.rs / model.rs (`node_names_are_prefixed_with_the_model_name`) and
// command_script_runner.rs (`assert_entity_exists_rejects_duplicate_names`), plus the name-order rule.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "retreat_engine_api/world.hpp"

namespace {

using retreat::engine_api::Entity;
using retreat::engine_api::NameErrorCode;
using retreat::engine_api::namespaced_name;
using retreat::engine_api::World;

struct Order {
    int value = 0;
};

TEST(Names, node_names_are_prefixed_with_the_model_name) {
    EXPECT_EQ(namespaced_name("fox", "b_Head_05"), "fox/b_Head_05");
}

TEST(Names, find_by_name_finds_the_one_entity) {
    World world;
    const Entity fox = world.spawn_named("fox").value();
    EXPECT_EQ(world.find_by_name("fox").value(), fox);
    const auto name = world.name_of(fox);
    if (!name.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(*name, "fox");
}

TEST(Names, find_by_name_fails_when_nothing_has_the_name) {
    World world;
    const auto found = world.find_by_name("ghost");
    ASSERT_FALSE(found);
    EXPECT_EQ(found.error().code, NameErrorCode::NotFound);
    EXPECT_EQ(found.error().message, "no entity is named `ghost`");
}

TEST(Names, a_lookup_that_finds_two_fails) {
    World world;
    ASSERT_TRUE(world.set_name(world.spawn(), "twin"));
    ASSERT_TRUE(world.set_name(world.spawn(), "twin"));
    const auto found = world.find_by_name("twin");
    ASSERT_FALSE(found);
    EXPECT_EQ(found.error().code, NameErrorCode::Ambiguous);
    EXPECT_NE(found.error().message.find("2 entities are named `twin`"), std::string::npos);
}

TEST(Names, ensure_name_is_free_and_spawn_named_refuse_a_taken_name) {
    World world;
    ASSERT_TRUE(world.spawn_named("box_1"));
    EXPECT_TRUE(world.ensure_name_is_free("box_2"));
    const auto taken = world.ensure_name_is_free("box_1");
    ASSERT_FALSE(taken);
    EXPECT_EQ(taken.error().code, NameErrorCode::Taken);
    EXPECT_EQ(taken.error().message, "an entity is already named `box_1`; choose another name");
    const std::size_t before = world.entity_count();
    EXPECT_FALSE(world.spawn_named("box_1"));
    EXPECT_EQ(world.entity_count(), before);
    EXPECT_FALSE(world.spawn_named(""));
}

TEST(Names, renaming_and_despawning_free_the_old_name) {
    World world;
    const Entity entity = world.spawn_named("old").value();
    ASSERT_TRUE(world.set_name(entity, "new"));
    EXPECT_TRUE(world.ensure_name_is_free("old"));
    EXPECT_EQ(world.find_by_name("new").value(), entity);
    ASSERT_TRUE(world.despawn(entity));
    EXPECT_TRUE(world.ensure_name_is_free("new"));
    EXPECT_EQ(world.named_entity_count(), 0U);
}

TEST(Names, a_name_view_survives_other_entities_losing_theirs_and_set_name_accepts_its_own_view) {
    World world;
    const Entity first = world.spawn_named("a").value();
    const Entity last = world.spawn_named("b").value();
    const auto view = world.name_of(last);
    if (!view.has_value()) {
        FAIL() << "expected a value";
    }
    ASSERT_TRUE(world.despawn(first));
    EXPECT_EQ(*view, "b");
    ASSERT_TRUE(world.set_name(last, *view));
    EXPECT_EQ(world.find_by_name("b").value(), last);
}

TEST(Names, name_order_does_not_depend_on_spawn_order) {
    const auto visit = [](const std::vector<std::string>& spawn_order) {
        World world;
        for (const std::string& name : spawn_order) {
            const Entity entity = world.spawn_named(name).value();
            world.add<Order>(entity, 1);
        }
        std::vector<std::string> visited;
        world.for_each_named_in_name_order<Order>(
            [&](Entity entity, Order&) { visited.emplace_back(world.name_of(entity).value()); });
        return visited;
    };
    const std::vector<std::string> expected = {"a", "b", "box_10", "box_2", "c"};
    EXPECT_EQ(visit({"c", "box_2", "a", "box_10", "b"}), expected);
    EXPECT_EQ(visit({"a", "b", "box_10", "box_2", "c"}), expected);
    EXPECT_EQ(visit({"b", "c", "box_10", "a", "box_2"}), expected);
}

TEST(Names, name_order_is_by_unsigned_byte_not_by_locale_or_signed_char) {
    World world;
    for (const std::string name : {"z", "\xC3\xA9", "Z", "a"}) {
        world.add<Order>(world.spawn_named(name).value(), 0);
    }
    std::vector<std::string> visited;
    world.for_each_named_in_name_order<Order>(
        [&](Entity entity, Order&) { visited.emplace_back(world.name_of(entity).value()); });
    const std::vector<std::string> expected = {"Z", "a", "z", "\xC3\xA9"};
    EXPECT_EQ(visited, expected);
}

TEST(Names, unnamed_entities_are_skipped_by_name_order_iteration) {
    World world;
    world.add<Order>(world.spawn(), 1);
    world.add<Order>(world.spawn_named("named").value(), 2);
    int visits = 0;
    world.for_each_named_in_name_order<Order>([&visits](Entity, Order&) { ++visits; });
    EXPECT_EQ(visits, 1);
}

TEST(Names, a_callback_may_spawn_and_despawn_while_iterating) {
    World world;
    const Entity a = world.spawn_named("a").value();
    const Entity b = world.spawn_named("b").value();
    world.add<Order>(a, 1);
    world.add<Order>(b, 2);
    std::vector<std::string> visited;
    world.for_each_named_in_name_order<Order>([&](Entity entity, Order&) {
        visited.emplace_back(world.name_of(entity).value());
        if (entity == a) {
            static_cast<void>(world.despawn(b));                  // b must then be skipped
            world.add<Order>(world.spawn_named("c").value(), 3);  // c is not in this pass
        }
    });
    EXPECT_EQ(visited, std::vector<std::string>{"a"});
    EXPECT_EQ(world.named_entity_count(), 2U);
}

}  // namespace
