// The pure ordering rule of schedule_order.hpp.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "retreat_engine_api/schedule_order.hpp"

namespace {

using retreat::engine_api::AppErrorCode;
using retreat::engine_api::compute_system_order;
using retreat::engine_api::Schedule;
using retreat::engine_api::set_desc;
using retreat::engine_api::SetDesc;
using retreat::engine_api::SystemDesc;
using retreat::engine_api::World;

void noop(World&) {}

SystemDesc make_system(std::string id, std::vector<std::string> after = {}, std::vector<std::string> before = {},
                       std::vector<std::string> in_sets = {}) {
    return SystemDesc{.id = std::move(id),
                      .run = &noop,
                      .in_sets = std::move(in_sets),
                      .after = std::move(after),
                      .before = std::move(before)};
}

std::vector<std::string> ids(const std::vector<SystemDesc>& systems, const std::vector<std::size_t>& order) {
    std::vector<std::string> result;
    result.reserve(order.size());
    for (const std::size_t index : order) {
        result.push_back(systems[index].id);
    }
    return result;
}

TEST(Order, systems_with_no_rules_run_in_registration_order) {
    const std::vector<SystemDesc> systems = {make_system("c"), make_system("a"), make_system("b")};
    const auto order = compute_system_order(Schedule::Update, systems, {});
    ASSERT_TRUE(order);
    EXPECT_EQ(ids(systems, *order), (std::vector<std::string>{"c", "a", "b"}));
}

TEST(Order, after_and_before_move_a_system_and_leave_the_rest_in_place) {
    const std::vector<SystemDesc> systems = {make_system("a", {"c"}), make_system("b"), make_system("c"),
                                             make_system("d", {}, {"b"})};
    const auto order = compute_system_order(Schedule::Update, systems, {});
    ASSERT_TRUE(order);
    EXPECT_EQ(ids(systems, *order), (std::vector<std::string>{"c", "a", "d", "b"}));
}

TEST(Order, a_set_stands_for_all_its_members) {
    const std::vector<SystemDesc> systems = {make_system("late", {"input"}), make_system("key_a", {}, {}, {"input"}),
                                             make_system("key_b", {}, {}, {"input"})};
    const std::vector<SetDesc> sets = {set_desc("input")};
    const auto order = compute_system_order(Schedule::FixedUpdate, systems, sets);
    ASSERT_TRUE(order);
    EXPECT_EQ(ids(systems, *order), (std::vector<std::string>{"key_a", "key_b", "late"}));
}

TEST(Order, sets_can_be_ordered_against_each_other_and_an_empty_set_is_fine) {
    const std::vector<SystemDesc> systems = {make_system("move", {}, {}, {"control"}),
                                             make_system("look", {}, {}, {"input"})};
    const std::vector<SetDesc> sets = {set_desc("control", {"input"}), set_desc("input"), set_desc("unused")};
    const auto order = compute_system_order(Schedule::FixedUpdate, systems, sets);
    ASSERT_TRUE(order);
    EXPECT_EQ(ids(systems, *order), (std::vector<std::string>{"look", "move"}));
}

TEST(Order, an_order_that_passes_through_an_empty_set_holds) {
    const std::vector<SystemDesc> systems = {make_system("control", {"input"}), make_system("script", {}, {"input"})};
    const std::vector<SetDesc> sets = {set_desc("input")};
    const auto order = compute_system_order(Schedule::Update, systems, sets);
    ASSERT_TRUE(order);
    EXPECT_EQ(ids(systems, *order), (std::vector<std::string>{"script", "control"}));
}

TEST(Order, the_result_does_not_depend_on_the_run_it_is_computed_in) {
    const std::vector<SystemDesc> systems = {make_system("a", {"d"}), make_system("b"), make_system("c", {"a"}),
                                             make_system("d")};
    const auto first = compute_system_order(Schedule::Update, systems, {});
    ASSERT_TRUE(first);
    for (int repeat = 0; repeat < 20; ++repeat) {
        EXPECT_EQ(compute_system_order(Schedule::Update, systems, {}).value(), *first);
    }
}

TEST(Order, an_unknown_reference_names_the_system_and_the_missing_id) {
    const std::vector<SystemDesc> systems = {make_system("a", {"ghost"})};
    const auto order = compute_system_order(Schedule::Update, systems, {});
    ASSERT_FALSE(order);
    EXPECT_EQ(order.error().code, AppErrorCode::UnknownReference);
    EXPECT_NE(order.error().message.find("`a`"), std::string::npos) << order.error().message;
    EXPECT_NE(order.error().message.find("`ghost`"), std::string::npos) << order.error().message;
}

TEST(Order, membership_in_an_undeclared_set_is_an_error) {
    const std::vector<SystemDesc> systems = {make_system("a", {}, {}, {"nowhere"})};
    const auto order = compute_system_order(Schedule::Update, systems, {});
    ASSERT_FALSE(order);
    EXPECT_NE(order.error().message.find("declare_set"), std::string::npos);
}

TEST(Order, a_cycle_is_an_error_that_names_its_systems) {
    const std::vector<SystemDesc> systems = {make_system("x"), make_system("a", {"b"}), make_system("b", {"c"}),
                                             make_system("c", {"a"})};
    const auto order = compute_system_order(Schedule::Update, systems, {});
    ASSERT_FALSE(order);
    EXPECT_EQ(order.error().code, AppErrorCode::OrderCycle);
    for (const char* id : {"`a`", "`b`", "`c`"}) {
        EXPECT_NE(order.error().message.find(id), std::string::npos) << order.error().message;
    }
    EXPECT_EQ(order.error().message.find("`x`"), std::string::npos) << order.error().message;
}

}  // namespace
