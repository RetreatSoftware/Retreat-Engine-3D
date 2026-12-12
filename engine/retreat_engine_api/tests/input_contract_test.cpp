// Ports the unit tests of retreat_engine_api/src/input_actions.rs and analog_input.rs.
#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

#include "retreat_engine_api/analog_input.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/input_actions.hpp"

namespace retreat::engine_api {
namespace {

InputActions with_jump() {
    InputActions actions;
    actions.add({.id = "jump", .command_line = "player.jump", .default_keys = {InputKey::Space}});
    return actions;
}

TEST(InputKeys, every_key_name_round_trips_and_names_are_unique) {
    std::set<std::string> seen;
    for (const InputKeyName& entry : input_key_names) {
        EXPECT_EQ(parse_input_key(entry.name), entry.key);
        EXPECT_EQ(input_key_name(entry.key), entry.name);
        EXPECT_TRUE(seen.insert(std::string(entry.name)).second) << entry.name;
    }
}

TEST(InputKeys, parse_ignores_case_and_lists_valid_keys_on_error) {
    EXPECT_EQ(parse_input_key("space"), InputKey::Space);
    const auto unknown = parse_input_key("Spcae");
    ASSERT_FALSE(unknown.has_value());
    EXPECT_NE(unknown.error().find("unknown key `Spcae`"), std::string::npos) << unknown.error();
    EXPECT_NE(unknown.error().find("MouseLeft"), std::string::npos) << unknown.error();
}

TEST(InputActions, register_installs_default_keys) {
    const InputActions actions = with_jump();
    EXPECT_EQ(actions.keys("jump"), std::vector<InputKey>{InputKey::Space});
    EXPECT_EQ(actions.command_line("jump"), "player.jump");
    EXPECT_EQ(actions.actions_for_key(InputKey::Space), std::vector<std::string>{"jump"});
}

TEST(InputActions, registering_an_action_twice_is_fatal) {
    InputActions actions = with_jump();
    EXPECT_THROW(actions.add({.id = "jump", .command_line = "x", .default_keys = {}}), FatalError);
}

TEST(InputActions, bind_and_unbind_change_the_keys) {
    InputActions actions = with_jump();
    ASSERT_TRUE(actions.bind("jump", InputKey::W).has_value());
    EXPECT_EQ(actions.key_names("jump"), "W, Space");
    ASSERT_TRUE(actions.unbind("jump", InputKey::Space).has_value());
    EXPECT_EQ(actions.keys("jump"), std::vector<InputKey>{InputKey::W});
    const auto unbound = actions.unbind("jump", InputKey::Space);
    ASSERT_FALSE(unbound.has_value());
    EXPECT_NE(unbound.error().find("not bound to `Space`"), std::string::npos) << unbound.error();
    const auto unknown = actions.bind("jmup", InputKey::W);
    ASSERT_FALSE(unknown.has_value());
    EXPECT_NE(unknown.error().find("no action `jmup`; actions: jump"), std::string::npos) << unknown.error();
}

TEST(InputActions, two_actions_on_one_key_both_fire_in_id_order) {
    InputActions actions;
    actions.add({.id = "b_second", .command_line = "x.b", .default_keys = {InputKey::E}});
    actions.add({.id = "a_first", .command_line = "x.a", .default_keys = {InputKey::E}});
    EXPECT_EQ(actions.actions_for_key(InputKey::E), (std::vector<std::string>{"a_first", "b_second"}));
}

TEST(InputActions, key_labels_follow_the_bindings_and_the_capture) {
    InputActions actions = with_jump();
    KeyCapture capture;
    const std::string line = "Jump [{key:jump}]";
    EXPECT_EQ(key_label_actions(line), std::vector<std::string>{"jump"});
    EXPECT_EQ(expand_key_labels(line, actions, capture), "Jump [Space]");
    ASSERT_TRUE(actions.set_keys("jump", {InputKey::Digit1}).has_value());
    EXPECT_EQ(expand_key_labels(line, actions, capture), "Jump [1]");
    ASSERT_TRUE(actions.set_keys("jump", {}).has_value());
    EXPECT_EQ(expand_key_labels(line, actions, capture), "Jump [unbound]");
    EXPECT_EQ(actions.default_keys("jump"), std::vector<InputKey>{InputKey::Space});
    capture.start("jump");
    EXPECT_EQ(expand_key_labels(line, actions, capture), "Jump [...]");
}

TEST(InputActions, a_capture_takes_one_key_and_escape_cancels_it) {
    KeyCapture capture;
    capture.start("jump");
    capture.press(InputKey::K);
    EXPECT_FALSE(capture.waiting_for().has_value());
    EXPECT_EQ(capture.take_result(), std::make_pair(std::string("jump"), InputKey::K));
    EXPECT_FALSE(capture.take_result().has_value());
    capture.start("jump");
    capture.press(InputKey::Escape);
    EXPECT_FALSE(capture.waiting_for().has_value());
    EXPECT_FALSE(capture.has_result());
}

TEST(InputActions, held_follows_the_keys_that_are_down) {
    InputActions actions = with_jump();
    EXPECT_FALSE(actions.is_held("jump"));
    actions.update_held([](InputKey key) { return key == InputKey::Space; });
    EXPECT_TRUE(actions.is_held("jump"));
    actions.update_held([](InputKey) { return false; });
    EXPECT_FALSE(actions.is_held("jump"));
    EXPECT_FALSE(actions.is_held("no_such_action"));
}

TEST(InputActions, held_only_actions_have_no_command_and_are_never_unknown) {
    InputActions actions;
    actions.add({.id = "hold", .command_line = std::string(held_only), .default_keys = {InputKey::Q}});
    EXPECT_TRUE(actions.contains("hold"));
    EXPECT_FALSE(actions.command_line("hold").has_value());
    EXPECT_TRUE(actions.actions_with_unknown_commands([](const std::string&) { return false; }).empty());
}

TEST(InputActions, unknown_commands_are_reported_with_their_action) {
    const InputActions actions = with_jump();
    const auto unknown = actions.actions_with_unknown_commands([](const std::string& id) { return id == "other"; });
    EXPECT_EQ(unknown, (std::vector<std::pair<std::string, std::string>>{{"jump", "player.jump"}}));
    EXPECT_TRUE(
        actions.actions_with_unknown_commands([](const std::string& id) { return id == "player.jump"; }).empty());
}

AnalogInput with_walk() {
    AnalogInput input;
    input.add_axis({.id = "walk_x", .negative_action = "left", .positive_action = "right"});
    return input;
}

TEST(AnalogInput, look_is_reported_for_exactly_one_tick) {
    AnalogInput input;
    const auto nothing_held = [](const std::string&) { return false; };
    input.add_look({3.0F, 1.0F});
    input.add_look({1.0F, 0.0F});
    EXPECT_EQ(input.look(), coresdk_math::Vec2{});
    input.update(nothing_held);
    EXPECT_EQ(input.look(), (coresdk_math::Vec2{4.0F, 1.0F}));
    input.update(nothing_held);
    EXPECT_EQ(input.look(), coresdk_math::Vec2{});
}

TEST(AnalogInput, an_axis_follows_its_actions_unless_forced) {
    AnalogInput input = with_walk();
    const auto nothing = [](const std::string&) { return false; };
    input.update([](const std::string& action) { return action == "left"; });
    EXPECT_EQ(input.axis("walk_x"), -1.0F);
    input.update([](const std::string&) { return true; });
    EXPECT_EQ(input.axis("walk_x"), 0.0F);
    ASSERT_TRUE(input.force_axis("walk_x", 0.5F).has_value());
    input.update(nothing);
    EXPECT_EQ(input.axis("walk_x"), 0.5F);
    ASSERT_TRUE(input.force_axis("walk_x", std::nullopt).has_value());
    input.update(nothing);
    EXPECT_EQ(input.axis("walk_x"), 0.0F);
    EXPECT_FALSE(input.force_axis("walk_x", 2.0F).has_value());
    const auto unknown = input.force_axis("nope", std::nullopt);
    ASSERT_FALSE(unknown.has_value());
    EXPECT_NE(unknown.error().find("walk_x"), std::string::npos) << unknown.error();
}

TEST(AnalogInput, an_axis_id_is_unique) {
    AnalogInput input = with_walk();
    EXPECT_THROW(input.add_axis({.id = "walk_x", .negative_action = "a", .positive_action = "b"}), FatalError);
}

}  // namespace
}  // namespace retreat::engine_api
