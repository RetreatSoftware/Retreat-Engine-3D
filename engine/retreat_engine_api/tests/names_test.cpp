// Ports of the Rust rules in entity_names.rs / model.rs (`node_names_are_prefixed_with_the_model_name`) and
// command_script_runner.rs (`assert_entity_exists_rejects_duplicate_names`), plus the name-order rule.
#include <gtest/gtest.h>

#include <chrono>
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

// A query few of many named entities match takes another path (sorted from the storage); the order is the same.
TEST(Names, a_query_that_matches_few_of_many_names_is_in_name_order_and_keeps_shared_names_in_arrival_order) {
    World world;
    for (int index = 0; index < 100; ++index) {
        static_cast<void>(world.spawn_named("filler_" + std::to_string(index)).value());
    }
    for (const std::string name : {"c", "a", "box_2", "box_10"}) {
        world.add<Order>(world.spawn_named(name).value(), 0);
    }
    const Entity first = world.spawn();
    const Entity second = world.spawn();
    world.add<Order>(second, 2);
    world.add<Order>(first, 1);
    ASSERT_TRUE(world.set_name(first, "b").has_value());
    ASSERT_TRUE(world.set_name(second, "b").has_value());
    world.add<Order>(world.spawn(), 9);  // unnamed: skipped
    std::vector<std::string> visited;
    std::vector<int> shared;
    world.for_each_named_in_name_order<Order>([&](Entity entity, Order& order) {
        visited.emplace_back(world.name_of(entity).value());
        if (world.name_of(entity).value() == "b") {
            shared.push_back(order.value);
        }
    });
    const std::vector<std::string> expected = {"a", "b", "b", "box_10", "box_2", "c"};
    EXPECT_EQ(visited, expected);
    EXPECT_EQ(shared, (std::vector<int>{1, 2}));
}

// A query that few of many named entities match takes a shorter way than walking every name; what it visits and in
// which order is the same.
struct Marked {
    int value = 0;
};

TEST(Names, a_sparse_query_visits_in_name_order_and_keeps_shared_names_in_arrival_order) {
    World world;
    for (int index = 0; index < 100; ++index) {
        static_cast<void>(world.spawn_named("filler_" + std::to_string(index)).value());
    }
    for (const std::string name : {"c", "a", "box_2", "box_10"}) {
        world.add<Order>(world.spawn_named(name).value(), 0);
    }
    const Entity first = world.spawn();
    const Entity second = world.spawn();
    world.add<Order>(second, 2);
    world.add<Order>(first, 1);
    ASSERT_TRUE(world.set_name(first, "b").has_value());
    ASSERT_TRUE(world.set_name(second, "b").has_value());
    world.add<Order>(world.spawn(), 9);  // unnamed: skipped
    std::vector<std::string> visited;
    std::vector<int> shared;
    world.for_each_named_in_name_order<Order>([&](Entity entity, Order& order) {
        visited.emplace_back(world.name_of(entity).value());
        if (world.name_of(entity).value() == "b") {
            shared.push_back(order.value);
        }
    });
    EXPECT_EQ(visited, (std::vector<std::string>{"a", "b", "b", "box_10", "box_2", "c"}));
    EXPECT_EQ(shared, (std::vector<int>{1, 2}));
}

TEST(Names, a_sparse_query_visits_a_later_entity_that_starts_to_match_during_the_walk) {
    World world;
    std::vector<Entity> entities;
    for (const std::string name : {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l"}) {
        entities.push_back(world.spawn_named(name).value());
    }
    world.add<Marked>(entities[1], 0);
    std::vector<std::string> visited;
    world.for_each_named_in_name_order<Marked>([&](Entity entity, Marked&) {
        visited.emplace_back(world.name_of(entity).value());
        if (entity == entities[1]) {
            world.add<Marked>(entities[0], 0);  // already passed
            world.add<Marked>(entities[5], 0);  // still to come
        }
    });
    EXPECT_EQ(visited, (std::vector<std::string>{"b", "f"}));
}

// The measured limit of a query's cost: it follows the matches, not the names (systems run every tick; listing all
// names took the crawler's idle server from 1.5 to 5 ms a tick). Walking 20,000 names 2,000 times takes seconds in a
// debug build; the sparse way takes milliseconds.
TEST(Names, a_query_with_few_matches_does_not_cost_a_walk_over_every_name) {
    World world;
    for (int index = 0; index < 20'000; ++index) {
        static_cast<void>(world.spawn_named("filler_" + std::to_string(index)).value());
    }
    world.add<Order>(world.spawn_named("match").value(), 0);
    world.for_each_named_in_name_order<Order>([](Entity, Order&) {});  // builds the name order once
    const auto start = std::chrono::steady_clock::now();
    int visits = 0;
    for (int call = 0; call < 2'000; ++call) {
        world.for_each_named_in_name_order<Order>([&visits](Entity, Order&) { ++visits; });
        world.for_each_named_in_name_order<Marked>([&visits](Entity, Marked&) { ++visits; });  // nothing matches
    }
    EXPECT_EQ(visits, 2'000);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(1));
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
