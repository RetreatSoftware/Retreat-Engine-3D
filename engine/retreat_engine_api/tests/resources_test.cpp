#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>

#include "retreat_engine_api/type_name.hpp"
#include "retreat_engine_api/world.hpp"

namespace {

using retreat::engine_api::FatalError;
using retreat::engine_api::type_name;
using retreat::engine_api::World;

struct Score {
    int value = 0;
};
struct Other {
    int value = 0;
};

// Fixed capacity, so a destructor that records into it cannot throw.
struct DestructionLog {
    std::array<std::string_view, 8> entries;
    std::size_t count = 0;
};
DestructionLog* destruction_log = nullptr;

struct LogsOnDestroy {
    std::string_view label;
    LogsOnDestroy() = default;
    explicit LogsOnDestroy(std::string_view new_label) : label(new_label) {}
    LogsOnDestroy(const LogsOnDestroy&) = default;
    LogsOnDestroy(LogsOnDestroy&& other) noexcept : label(other.label) {
        other.label = {};
    }
    LogsOnDestroy& operator=(const LogsOnDestroy&) = default;
    LogsOnDestroy& operator=(LogsOnDestroy&&) = default;
    ~LogsOnDestroy() {
        if (destruction_log != nullptr && !label.empty() && destruction_log->count < destruction_log->entries.size()) {
            destruction_log->entries.at(destruction_log->count) = label;
            ++destruction_log->count;
        }
    }
};
struct FirstResource : LogsOnDestroy {
    FirstResource() : LogsOnDestroy("first") {}
};
struct SecondResource : LogsOnDestroy {
    SecondResource() : LogsOnDestroy("second") {}
};

TEST(Resources, type_name_is_readable) {
    EXPECT_EQ(type_name<Score>(), "(anonymous namespace)::Score");
}

TEST(Resources, one_value_per_type_and_insert_replaces) {
    World world;
    world.insert_resource(Score{.value = 1});
    world.insert_resource(Other{.value = 7});
    EXPECT_EQ(world.resource<Score>().value, 1);
    world.insert_resource(Score{.value = 2});
    EXPECT_EQ(world.resource<Score>().value, 2);
    EXPECT_EQ(world.resource<Other>().value, 7);
}

TEST(Resources, const_access_is_read_only_access_to_the_same_value) {
    World world;
    world.insert_resource(Score{.value = 4});
    const auto& view = world.resource<const Score>();
    world.resource<Score>().value = 5;
    EXPECT_EQ(view.value, 5);
}

TEST(Resources, a_missing_resource_says_which_and_how_to_fix_it) {
    World world;
    EXPECT_EQ(world.try_resource<Score>(), nullptr);
    EXPECT_FALSE(world.has_resource<Score>());
    try {
        static_cast<void>(world.resource<Score>());
        FAIL() << "resource must throw when missing";
    } catch (const FatalError& error) {
        const std::string message = error.what();
        EXPECT_NE(message.find("Score"), std::string::npos) << message;
        EXPECT_NE(message.find("insert_resource"), std::string::npos) << message;
    }
}

TEST(Resources, init_keeps_an_existing_value_and_makes_a_default_otherwise) {
    World world;
    EXPECT_EQ(world.init_resource<Score>().value, 0);
    world.resource<Score>().value = 3;
    EXPECT_EQ(world.init_resource<Score>().value, 3);
}

TEST(Resources, references_stay_valid_when_more_resources_are_inserted) {
    World world;
    const Score& score = world.insert_resource(Score{.value = 9});
    for (int index = 0; index < 100; ++index) {
        world.insert_resource(Other{.value = index});
    }
    EXPECT_EQ(score.value, 9);
    EXPECT_EQ(&score, &world.resource<Score>());
}

TEST(Resources, destruction_runs_in_reverse_insertion_order) {
    DestructionLog log;
    destruction_log = &log;
    {
        World world;
        world.insert_resource(FirstResource{});
        world.insert_resource(SecondResource{});
        log.count = 0;  // drop the temporaries' entries
    }
    destruction_log = nullptr;
    ASSERT_EQ(log.count, 2U);
    EXPECT_EQ(log.entries.at(0), "second");
    EXPECT_EQ(log.entries.at(1), "first");
}

}  // namespace
