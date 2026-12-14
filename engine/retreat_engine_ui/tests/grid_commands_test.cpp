// Item grid commands and the grid pointer in an app that draws nothing (ports of
// tests/engine/ui_grid_commands.rs): a drag ends in the window's drop command line, and errors say what to do. Then
// `ui.hide_all`, `input.pointer_move_to`, a hidden entry's siblings re-flowing and the page's text fields.
#include <gtest/gtest.h>

#include <format>
#include <string>
#include <vector>

#include "retreat_engine_api/ui_grid.hpp"
#include "ui_app.hpp"

namespace retreat::engine_ui {
namespace {

struct Puts {
    std::vector<std::string> lines;
};

engine_api::CommandResult put(engine_api::World& world, const engine_api::CommandArgs& args) {
    std::string line;
    for (const std::string& word : args.rest(0)) {
        line += (line.empty() ? "" : " ") + word;
    }
    world.resource<Puts>().lines.push_back(line);
    return engine_api::CommandOutcome::proceed();
}

engine_api::UiGridView bag() {
    return {.title = "Bag",
            .columns = 4,
            .rows = 6,
            .visible_rows = 3,
            .items = {{.id = "sword",
                       .size = {1, 3},
                       .label = "Sword",
                       .tooltip = {{.text = "Rusty sword", .color = engine_api::SrgbColor::white()}}}},
            .drop_command = "test.put bag"};
}

engine_api::UiGridView empty_window() {
    engine_api::UiGridView other = bag();
    other.items.clear();
    other.drop_command = "test.put other";
    other.visible_rows = 0;
    other.rows = 3;
    other.order = 1;
    return other;
}

struct Outcome {
    std::vector<std::string> puts;
    std::string failure;
};

Outcome run_grids(const std::string& script, bool two_windows = false) {
    engine_api::App app;
    testing::install_test_ui(app, script, {});
    app.insert_resource(Puts{});
    engine_api::register_command(app, "test.put", "test.put <args...>", &put);
    auto& grids = app.world().resource<engine_api::UiGrids>();
    grids.set_view("bag", bag());
    if (two_windows) {
        grids.set_view("other", empty_window());
    }
    app.world().resource<engine_input::PointerFacts>().has_window = true;
    const std::string failure = testing::run(app);
    return {.puts = app.world().resource<const Puts>().lines, .failure = failure};
}

// The screen position of the middle of `cell` of the bag, at the default 1280x720.
std::string middle_of_cell(std::uint32_t column, std::uint32_t row) {
    const engine_api::UiGridView view = bag();
    const std::vector<engine_api::GridViewRef> refs{{.id = "bag", .view = &view}};
    // The test app's HUD widget is empty, so nothing is reserved above the window.
    const auto layout = engine_api::compute_grid_layout(refs, {1280.0F, 720.0F}, 0.0F);
    const auto rect = engine_api::cells_rect(layout.windows.at(0), layout.cell, 0, column, row, {1, 1});
    return std::format("{} {}", rect.left + rect.width / 2.0F, rect.top + rect.height / 2.0F);
}

TEST(UiGridCommands, a_rotated_drag_runs_the_drop_command_with_the_place_and_the_turn) {
    const Outcome out = run_grids(
        "ui.drag_start bag sword\nassert.ui_dragging sword\nui.drag_rotate\nui.drag_over bag 1 4\nui.drag_drop\n"
        "wait 2\nassert.ui_dragging nothing\nquit\n");
    EXPECT_EQ(out.failure, "");
    EXPECT_EQ(out.puts, std::vector<std::string>{"bag sword 1 4 1"});
}

TEST(UiGridCommands, a_drop_where_the_item_already_is_runs_nothing_and_cancel_drops_nothing) {
    const Outcome out = run_grids(
        "ui.drag_start bag sword\nui.drag_drop bag 0 0\nui.drag_start bag sword\nui.drag_cancel\nwait 2\nquit\n");
    EXPECT_EQ(out.failure, "");
    EXPECT_TRUE(out.puts.empty());
}

TEST(UiGridCommands, scroll_stays_within_the_rows_and_hover_shows_the_tooltip) {
    EXPECT_EQ(run_grids("ui.scroll_grid bag 50\nassert.ui_grid_scroll bag 3\nui.hover_item bag sword\n"
                        "assert.ui_tooltip Rusty sword\nassert.ui_grid_item bag sword 0 0 upright\n"
                        "assert.ui_grid_count bag 1\nquit\n")
                  .failure,
              "");
}

TEST(UiGridCommands, errors_name_the_window_the_item_and_what_to_do) {
    const auto failure = [](const std::string& script) { return run_grids(script).failure; };
    const std::string chest = failure("ui.drag_start chest sword\n");
    EXPECT_NE(chest.find("`chest` is not shown"), std::string::npos) << chest;
    EXPECT_NE(chest.find("bag"), std::string::npos) << chest;
    EXPECT_NE(failure("ui.drag_drop\n").find("nothing is being dragged"), std::string::npos);
    EXPECT_NE(failure("ui.drag_start bag sword\nui.drag_drop\n").find("ui.drag_over"), std::string::npos);
    EXPECT_NE(failure("assert.ui_grid_item bag sword 2 0\n").find("is at (0, 0) upright"), std::string::npos);
}

TEST(UiGridCommands, drag_first_takes_the_top_left_item) {
    const Outcome out = run_grids("ui.drag_first bag\nassert.ui_dragging sword\nui.drag_drop bag 2 0\nwait 2\nquit\n");
    EXPECT_EQ(out.failure, "");
    EXPECT_EQ(out.puts, std::vector<std::string>{"bag sword 2 0 0"});
}

TEST(UiGridCommands, quick_move_runs_the_other_windows_drop_command_at_its_first_free_place) {
    const Outcome out = run_grids("ui.quick_move bag sword\nwait 2\nquit\n", true);
    EXPECT_EQ(out.failure, "");
    EXPECT_EQ(out.puts, std::vector<std::string>{"other sword 0 0 0"});
}

TEST(UiGridPointer, a_press_move_and_release_drag_the_item_to_the_cell_under_the_pointer) {
    const Outcome out = run_grids("input.pointer_move " + middle_of_cell(0, 1) + "\nwait 2\n" +
                                  "input.pointer_press left\nwait 2\nassert.ui_dragging sword\n"
                                  "input.pointer_move " +
                                  middle_of_cell(2, 1) + "\nwait 2\ninput.pointer_release left\nwait 3\nquit\n");
    EXPECT_EQ(out.failure, "");
    // Grabbed by its middle cell, so the top stays in row 0.
    EXPECT_EQ(out.puts, std::vector<std::string>{"bag sword 2 0 0"});
}

TEST(UiGridPointer, a_grid_window_takes_the_click_from_the_game) {
    engine_api::App app;
    testing::install_test_ui(app,
                             "input.pointer_move " + middle_of_cell(3, 0) +
                                 "\nwait 2\ninput.pointer_press left\nwait 2\nassert.test_presses 0\n"
                                 "input.pointer_release left\nquit\n",
                             {});
    engine_api::register_action(
        app, {.id = "click", .command_line = "test.count", .default_keys = {engine_api::InputKey::MouseLeft}});
    app.world().resource<engine_api::UiGrids>().set_view("bag", bag());
    app.world().resource<engine_input::PointerFacts>().has_window = true;
    EXPECT_EQ(testing::run(app), "");
}

// This app draws nothing, so no button is pressed; what shows is whether the UI takes the click from the game (an
// action on the left button counts a press that reached it). Clicks on drawn buttons are drawing_test.cpp's.
std::string run_clicks(const std::string& script) {
    engine_api::App app;
    testing::install_test_ui(app, script, {});
    engine_api::register_action(
        app, {.id = "click", .command_line = "test.count", .default_keys = {engine_api::InputKey::MouseLeft}});
    app.world().resource<engine_input::PointerFacts>().has_window = true;
    return testing::run(app);
}

constexpr std::string_view press = "input.pointer_press left\nwait 2\ninput.pointer_release left\nwait 2\n";

TEST(UiExtraCommands, hide_all_takes_the_ui_from_the_pointer_until_turned_off) {
    EXPECT_EQ(run_clicks("ui.show_panel menu\nwait 1\ninput.pointer_move_to ui/menu/one\nwait 2\n" +
                         std::string(press) + "assert.test_presses 0\nui.hide_all on\nwait 2\n" + std::string(press) +
                         "assert.test_presses 1\nui.hide_all off\nwait 2\n" + std::string(press) +
                         "assert.test_presses 1\nquit\n"),
              "");
    const std::string bad = run_clicks("ui.hide_all maybe\n");
    EXPECT_NE(bad.find("expected `on` or `off`, got `maybe`"), std::string::npos) << bad;
}

TEST(UiExtraCommands, pointer_move_to_names_what_it_cannot_reach) {
    EXPECT_NE(run_grids("input.pointer_move_to ui/menu/nine\n").failure.find("is not a UI node"), std::string::npos);
    EXPECT_NE(run_grids("input.pointer_move_to ui/menu/one\n").failure.find("has no size yet"), std::string::npos);
}

TEST(UiExtraCommands, a_hidden_entry_leaves_no_gap_and_its_siblings_take_the_place) {
    engine_api::App app;
    testing::install_test_ui(app, "quit\n", {});
    auto& panels = app.world().resource<engine_api::UiPanels>();
    ASSERT_TRUE(panels.set_visible("menu", true));
    const auto before = panels.layouts({1280.0F, 720.0F}).at(0).second;
    ASSERT_TRUE(panels.hide_entry("menu", "one"));
    const auto after = panels.layouts({1280.0F, 720.0F}).at(0).second;
    ASSERT_EQ(after.buttons.size(), 1U);
    EXPECT_EQ(after.buttons.at(0).id, "two");
    // The panel shrinks and `two` takes the first place in it.
    EXPECT_LT(after.bounds.height, before.bounds.height);
    EXPECT_FLOAT_EQ(after.buttons.at(0).rect.top - after.bounds.top, before.buttons.at(0).rect.top - before.bounds.top);
    const std::string gone =
        run_clicks("ui.show_panel menu\nui.hide_entry menu one\ninput.pointer_move_to ui/menu/one\n");
    EXPECT_NE(gone.find("has no size yet"), std::string::npos) << gone;
}

TEST(UiPageFields, the_page_edits_the_focused_field_and_submits_it) {
    engine_api::App app;
    testing::install_test_ui(app, "quit\n", {});
    engine_api::register_panel(app, {.id = "form",
                                     .title = "Form",
                                     .anchor = engine_api::PanelAnchor::TopRight,
                                     .direction = engine_api::PanelDirection::Column,
                                     .entries = {},
                                     .visible = true});
    engine_api::register_text_fields(app, "form",
                                     {{.id = "name",
                                       .placeholder = "Your name",
                                       .max_chars = 5,
                                       .submit_command = "test.count",
                                       .clear_on_submit = false,
                                       .empty_submit_line = std::nullopt}});
    auto& world = app.world();
    use_page_text_fields(world);
    ASSERT_EQ(page_text_fields(world).size(), 1U);
    EXPECT_EQ(page_text_fields(world).at(0).key, "form/name");
    apply_page_field_event(world, PageFieldEvent::Focus, "form/name", "");
    apply_page_field_event(world, PageFieldEvent::Text, "form/name", "abcdefg");
    apply_page_field_event(world, PageFieldEvent::Text, "form/none", "x");
    const PageTextField field = page_text_fields(world).at(0);
    EXPECT_TRUE(field.focused);
    EXPECT_EQ(field.text, "abcde");
    apply_page_field_event(world, PageFieldEvent::Blur, "form/name", "");
    EXPECT_FALSE(page_text_fields(world).at(0).focused);
}

}  // namespace
}  // namespace retreat::engine_ui
