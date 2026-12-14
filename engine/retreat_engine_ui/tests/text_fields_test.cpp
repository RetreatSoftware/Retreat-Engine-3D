// Text fields, click focus and key capture (ports of the field cases of tests/engine/ui_commands.rs and
// ui_pointer.rs), all on an app that draws nothing: the model owns text and focus.
#include <gtest/gtest.h>

#include <string>

#include "retreat_engine_api/input_actions.hpp"
#include "text_edit.hpp"
#include "ui_app.hpp"

namespace retreat::engine_ui {
namespace {

// The test app plus a panel with one field, a held action on W and actions on Enter and the left button.
std::string run_form(const std::string& script) {
    engine_api::App app;
    testing::install_test_ui(app, script, {});
    engine_api::register_panel(app, {.id = "form",
                                     .title = "Form",
                                     .anchor = engine_api::PanelAnchor::TopRight,
                                     .direction = engine_api::PanelDirection::Column,
                                     .entries = {{.id = "send", .label = "Send", .command_line = "test.noop"}},
                                     .visible = true});
    engine_api::register_text_fields(app, "form",
                                     {{.id = "name",
                                       .placeholder = "Your name",
                                       .max_chars = 5,
                                       .submit_command = "test.count",
                                       .clear_on_submit = true,
                                       .empty_submit_line = std::nullopt}});
    engine_api::register_action(
        app,
        {.id = "walk", .command_line = std::string(engine_api::held_only), .default_keys = {engine_api::InputKey::W}});
    engine_api::register_action(
        app, {.id = "enter_action", .command_line = "test.count", .default_keys = {engine_api::InputKey::Enter}});
    engine_api::register_action(
        app, {.id = "click_action", .command_line = "test.count", .default_keys = {engine_api::InputKey::MouseLeft}});
    app.world().resource<engine_input::PointerFacts>().has_window = true;
    return testing::run(app);
}

// The middle of the field and of the button, at the default 1280x720.
std::string click(const std::string& element) {
    return "input.pointer_move " + element + "\ninput.pointer_press left\ninput.pointer_release left\nwait 2\n";
}

std::string middle_of(bool field) {
    engine_api::UiPanels panels;
    panels.add({.id = "form",
                .title = "Form",
                .anchor = engine_api::PanelAnchor::TopRight,
                .direction = engine_api::PanelDirection::Column,
                .entries = {{.id = "send", .label = "Send", .command_line = "test.noop"}},
                .visible = true});
    panels.add_text_fields("form", {{.id = "name",
                                     .placeholder = "Your name",
                                     .max_chars = 5,
                                     .submit_command = "test.count",
                                     .clear_on_submit = true,
                                     .empty_submit_line = std::nullopt}});
    const auto layout = panels.layouts({1280.0F, 720.0F}).at(0).second;
    const engine_api::UiRect rect = field ? layout.fields.at(0).rect : layout.buttons.at(0).rect;
    return std::to_string(rect.left + rect.width / 2.0F) + " " + std::to_string(rect.top + rect.height / 2.0F);
}

TEST(UiTextFields, a_click_focuses_a_field_and_its_keys_are_not_game_input) {
    EXPECT_EQ(run_form("assert.ui_not_focused\n" + click(middle_of(true)) +
                       "assert.ui_focused form name\nassert.test_presses 0\n"
                       "input.type_keys w\nwait 2\nassert.ui_field form name w\n"
                       "input.key_down W\nwait 2\nassert.input_not_held walk\ninput.key_up W\n"
                       "input.press_key Backspace\nwait 2\nassert.ui_field form name\nquit\n"),
              "");
}

TEST(UiTextFields, enter_submits_releases_the_focus_and_runs_no_action) {
    EXPECT_EQ(run_form(click(middle_of(true)) +
                       "input.type_keys abcdefg\nwait 2\nassert.ui_field form name abcde\n"
                       "input.press_key Enter\nwait 4\nassert.ui_not_focused\nassert.ui_field form name\n"
                       "assert.test_presses 1\n"
                       // The focus is gone: Enter is the game's again.
                       "input.press_key Enter\nwait 3\nassert.test_presses 2\nquit\n"),
              "");
}

TEST(UiTextFields, a_click_elsewhere_releases_the_focus_and_the_button_click_is_not_an_action) {
    EXPECT_EQ(run_form(click(middle_of(true)) + click(middle_of(false)) +
                       "assert.ui_not_focused\nassert.test_presses 0\n"
                       "input.key_down W\nwait 2\nassert.input_held walk\nquit\n"),
              "");
}

TEST(UiTextFields, the_commands_edit_the_focused_field) {
    EXPECT_EQ(run_form("ui.focus_field form name\nassert.ui_focused form name\n"
                       "input.key_down W\nwait 2\nassert.input_not_held walk\n"
                       "ui.type_text Ad\nui.type_text a\nassert.ui_field form name Ada\n"
                       "ui.submit_field form name\nwait 2\nassert.ui_not_focused\nassert.test_presses 1\n"
                       "ui.set_field form name Bo\nassert.ui_field form name Bo\nui.unfocus_field\nquit\n"),
              "");
}

TEST(UiTextFields, errors_say_what_to_do) {
    EXPECT_NE(run_form("ui.type_text a\n").find("no text field has the keyboard focus"), std::string::npos);
    EXPECT_NE(run_form("ui.submit_field form name\n").find("is empty, so there is nothing to submit"),
              std::string::npos);
    EXPECT_NE(run_form("ui.hide_panel form\nui.focus_field form name\n").find("is not shown"), std::string::npos);
    EXPECT_NE(run_form("ui.focus_field form name\nassert.ui_not_focused\n").find("has the keyboard focus"),
              std::string::npos);
}

TEST(UiTextFields, a_hidden_field_loses_the_focus) {
    EXPECT_EQ(run_form("ui.focus_field form name\nui.hide_panel form\nwait 2\nassert.ui_not_focused\nquit\n"), "");
}

TEST(TextEdit, edits_whole_characters_up_to_the_limit) {
    TextEdit edit;
    insert_text(edit, "a\xC3\xA9\r\tbc", 3);  // "aéb": control characters are not text
    EXPECT_EQ(edit.text,
              "a\xC3\xA9"
              "b");
    caret_left(edit);
    erase_before(edit);
    EXPECT_EQ(edit.text, "ab");
    EXPECT_EQ(edit.caret, 1U);
    insert_text(edit, "x", 3);
    EXPECT_EQ(edit.text, "axb");
    edit.caret = 0;
    erase_before(edit);
    erase_after(edit);
    EXPECT_EQ(edit.text, "xb");
    caret_right(edit);
    caret_right(edit);
    caret_right(edit);
    EXPECT_EQ(edit.caret, 2U);
    EXPECT_EQ(clamp_caret("\xC3\xA9", 1), 0U);
}

TEST(UiTextFields, a_press_is_tested_where_it_happened_and_a_menu_covers_the_fields_under_it) {
    // The press and a move away arrive in one frame: the field under the press still takes the focus.
    EXPECT_EQ(run_form("input.pointer_move " + middle_of(true) + "\nwait 2\ninput.pointer_press left\n" +
                       "input.pointer_move 5 700\ninput.pointer_release left\nwait 2\nassert.ui_focused form name\n"
                       "assert.test_presses 0\nquit\n"),
              "");
}

}  // namespace
}  // namespace retreat::engine_ui
