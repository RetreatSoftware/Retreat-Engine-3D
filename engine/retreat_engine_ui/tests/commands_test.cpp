// The `ui.*` commands in an app that draws nothing. Replaces tests/engine/ui_commands.rs (all but
// `hide_all_hides_every_ui_root_until_turned_off`: `ui.hide_all` is task U2).
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "files.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_ui/view.hpp"
#include "ui_app.hpp"

namespace retreat::engine_ui {
namespace {

std::string failure_of(const std::string& script) {
    engine_api::App app;
    testing::install_test_ui(app, script, {});
    const std::string failure = testing::run(app);
    EXPECT_NE(failure, "") << script;
    return failure;
}

void expect_in(const std::string& text, const std::string& part) {
    EXPECT_NE(text.find(part), std::string::npos) << text;
}

std::vector<std::string> entry_ids(const engine_api::UiPanels& panels) {
    std::vector<std::string> ids;
    for (const engine_api::UiButtonEntry& entry : panels.visible_entries("menu")) {
        ids.push_back(entry.id);
    }
    return ids;
}

TEST(UiView, the_loading_screen_covers_everything_while_art_loads) {
    const engine_api::UiPanels panels;
    const engine_api::UiHud hud;
    const engine_api::UiTheme theme;
    const engine_api::UiTextFields fields;
    const engine_api::UiGrids grids;
    const engine_api::GridLayout grid_layout;
    const std::set<std::string, std::less<>> icons;
    ViewInput input{.panels = panels,
                    .hud = hud,
                    .theme = theme,
                    .fields = fields,
                    .grids = grids,
                    .grid_layout = grid_layout,
                    .pointer = std::nullopt,
                    .icons = icons,
                    .viewport = {800.0F, 600.0F},
                    .label = [](const std::string& text) { return text; }};
    const ViewNode without = build_view(input);
    input.art_loading = true;
    const ViewNode with = build_view(input);
    ASSERT_EQ(with.children.size(), without.children.size() + 1);
    const ViewNode& screen = with.children.back();
    EXPECT_EQ(screen.key, "art_loading_screen");
    EXPECT_NE(screen.style.find("width:800px"), std::string::npos) << screen.style;
}

TEST(UiCommands, show_and_hide_change_the_panel_and_its_entries) {
    engine_api::App shown;
    testing::install_test_ui(shown,
                             "ui.show_panel menu\nui.hide_entry menu one\nui.hide_entry menu one\nui.list\nquit\n", {});
    ASSERT_EQ(testing::run(shown), "");
    const auto& panels = shown.world().resource<const engine_api::UiPanels>();
    EXPECT_TRUE(panels.is_visible("menu"));
    EXPECT_EQ(entry_ids(panels), std::vector<std::string>{"two"});

    engine_api::App hidden;
    testing::install_test_ui(
        hidden, "ui.show_panel menu\nui.hide_entry menu one\nui.show_entry menu one\nui.hide_panel menu\nquit\n", {});
    ASSERT_EQ(testing::run(hidden), "");
    const auto& after = hidden.world().resource<const engine_api::UiPanels>();
    EXPECT_FALSE(after.is_visible("menu"));
    EXPECT_EQ(entry_ids(after).size(), 2U);
}

TEST(UiCommands, errors_name_the_command_the_bad_value_and_the_choices) {
    expect_in(failure_of("ui.show_panel menue\nquit\n"), "no panel `menue`; panels: menu");
    expect_in(failure_of("ui.hide_entry menu three\nquit\n"), "panel `menu` has no entry `three`; entries: one, two");
    expect_in(failure_of("ui.show_panel\nquit\n"), "usage: ui.show_panel <panel>");
}

TEST(UiCommands, pressing_a_button_that_is_not_shown_says_why) {
    expect_in(failure_of("ui.press menu one\nquit\n"), "button `one` of panel `menu` is not shown");
    expect_in(failure_of("ui.press menu nine\nquit\n"), "has no entry `nine`");
}

TEST(UiCommands, a_panel_entry_with_an_unregistered_command_fails_the_start) {
    engine_api::App app;
    testing::install_test_ui(app, "quit\n", {});
    engine_api::register_panel(app, {.id = "broken",
                                     .title = std::nullopt,
                                     .anchor = engine_api::PanelAnchor::TopLeft,
                                     .direction = engine_api::PanelDirection::Row,
                                     .entries = {{.id = "one", .label = "One", .command_line = "test.missing"}},
                                     .visible = true});
    try {
        (void)testing::run(app);
        FAIL() << "the start must fail";
    } catch (const engine_api::FatalError& error) {
        expect_in(error.what(), "UI panel entry `broken/one` runs command `test.missing`");
    }
}

TEST(UiCommands, a_widget_text_is_set_asserted_and_hidden_by_command) {
    engine_api::App app;
    testing::install_test_ui(app, "ui.set_text status round 2 of 3\nassert.ui_text status round 2 of 3\nquit\n", {});
    EXPECT_EQ(testing::run(app), "");
    expect_in(failure_of("ui.hide_widget status\nassert.ui_text status\nquit\n"), "is hidden");
    expect_in(failure_of("ui.set_text nope x\nquit\n"), "status");
}

TEST(UiCommands, a_panels_state_is_asserted_without_rendering) {
    engine_api::App app;
    testing::install_test_ui(
        app, "assert.ui_panel_state menu hidden\nui.show_panel menu\nassert.ui_panel_state menu shown\nquit\n", {});
    EXPECT_EQ(testing::run(app), "");
    expect_in(failure_of("assert.ui_panel_state menu shown\n"), "panel `menu` is hidden");
    expect_in(failure_of("assert.ui_panel_state nothing shown\n"), "there is no panel `nothing`");
}

TEST(UiCommands, without_drawing_a_press_runs_a_shown_entry_and_refuses_a_hidden_one) {
    engine_api::App app;
    testing::install_test_ui(
        app, "ui.show_panel menu\nui.press menu one\nwait 2\nui.hide_entry menu one\nui.press menu one\n", {});
    const std::string failure = testing::run(app);
    expect_in(failure, "test.cmds:5");
    expect_in(failure, "not shown");
}

TEST(UiCommands, toggle_debug_shows_and_hides_debug_panels) {
    engine_api::App app;
    testing::install_test_ui(app,
                             "assert.ui_debug hidden\nui.toggle_debug\nassert.ui_debug shown\nui.toggle_debug\n"
                             "assert.ui_debug hidden\nquit\n",
                             {});
    EXPECT_EQ(testing::run(app), "");
    expect_in(failure_of("assert.ui_debug shown\nquit\n"), "debug panels are hidden");
}

// Why a load failed; empty when it has not.
std::string failure_of(const engine_core::AssetLoad& load) {
    if (load.result && !load.result->has_value()) {
        return load.result->error().message;
    }
    return {};
}

TEST(UiAssets, a_path_stays_inside_the_folder_and_an_app_without_a_source_says_so) {
    engine_api::App app;
    const auto escaped = load_ui_file(app.world(), "../secret.png", UiFileKind::Image);
    expect_in(failure_of(*escaped), "..");
    const auto sourceless = load_ui_file(app.world(), "fonts/Cinzel.ttf", UiFileKind::Font);
    expect_in(failure_of(*sourceless), "cannot load assets");
}

}  // namespace
}  // namespace retreat::engine_ui
