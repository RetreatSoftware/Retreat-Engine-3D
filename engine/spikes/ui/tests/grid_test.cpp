// Grid rules (ports of the matching cases of crates/retreat_engine_api/src/ui_grid.rs) and commands.
#include "grid.hpp"

#include <gtest/gtest.h>

#include "commands.hpp"

namespace retreat_spike_ui {
namespace {

GridView bag() {
    GridView view;
    view.id = "bag";
    view.columns = 6;
    view.rows = 4;
    view.drop_command = "grid.move bag";
    view.items = {{.id = "sword", .x = 0, .y = 0, .width = 1, .height = 3},
                  {.id = "potion", .x = 2, .y = 0, .width = 1, .height = 1}};
    return view;
}

TEST(GridLayoutTest, WindowsStandSideBySideAndShrinkTheirCellsInASmallView) {
    GridView other = bag();
    other.id = "chest";
    other.order = 1;
    const GridLayout wide = compute_grid_layout({bag(), other}, {.x = 1280.0F, .y = 720.0F}, 0.0F);
    ASSERT_EQ(wide.windows.size(), 2U);
    EXPECT_EQ(wide.cell, GRID_CELL);
    EXPECT_EQ(wide.windows[0].grid, "bag");
    EXPECT_EQ(wide.windows[0].rect.top, wide.windows[1].rect.top);
    const GridLayout narrow = compute_grid_layout({bag(), other}, {.x = 420.0F, .y = 720.0F}, 0.0F);
    EXPECT_LT(narrow.cell, GRID_CELL);
    EXPECT_LE(narrow.windows[1].rect.left + narrow.windows[1].rect.width, 420.0F);
}

TEST(GridRulesTest, HitTestingFindsTheCellAndTheItem) {
    const GridView view = bag();
    const GridLayout layout = compute_grid_layout({view}, {.x = 1280.0F, .y = 720.0F}, 0.0F);
    const GridWindow& window = layout.windows[0];
    const Vec2 second_cell{.x = window.cells.left + 0.5F * layout.cell, .y = window.cells.top + 1.5F * layout.cell};
    const auto found_cell = cell_at(window, layout.cell, second_cell);
    ASSERT_TRUE(found_cell.has_value());
    const Cell cell_found = found_cell.value_or(Cell{});
    EXPECT_EQ(cell_found.y, 1);
    const GridItem* found_item = item_at(view, window, layout.cell, second_cell);
    ASSERT_NE(found_item, nullptr);
    EXPECT_EQ(found_item->id, "sword");
}

TEST(GridRulesTest, ADropKeepsTheGrabbedCellUnderThePointerAndInsideTheGrid) {
    const GridView view = bag();
    const Cell origin = drop_origin(view, {.x = 5, .y = 3}, {.x = 0, .y = 2}, {.x = 1, .y = 3});
    EXPECT_EQ(origin.x, 5);
    EXPECT_EQ(origin.y, 1);
    EXPECT_TRUE(fits_at(view, "sword", {1, 3}, origin));
    EXPECT_FALSE(fits_at(view, "sword", {1, 3}, {2, 0}));  // the potion is there
    EXPECT_TRUE(fits_at(view, "sword", {1, 3}, {0, 1}));   // its own cells do not block it
}

TEST(GridRulesTest, RotatingADraggedItemKeepsTheGrabInside) {
    const GridView view = bag();
    Drag drag{.grid = "bag", .item = "sword", .grab = {.x = 0, .y = 2}};
    rotate_drag(drag, view.items[0]);
    EXPECT_TRUE(drag.rotated);
    EXPECT_EQ(drag.grab.x, 2);
    EXPECT_EQ(drag.grab.y, 0);
    EXPECT_EQ(drop_command_line(view, "sword", {1, 2}, true), "grid.move bag sword 1 2 1");
}

TEST(CommandTest, RunsByIdAndNamesUnknownCommands) {
    CommandRegistry registry;
    std::string seen;
    EXPECT_TRUE(registry.add("ui.echo", [&](const CommandArgs& args) -> CommandResult {
        seen = args.at(0) + "|" + args.at(1);
        return {};
    }));
    EXPECT_FALSE(registry.add("ui.echo", {}));
    EXPECT_TRUE(registry.run("ui.echo a \"two words\"").has_value());
    EXPECT_EQ(seen, "a|two words");
    EXPECT_FALSE(registry.run("ui.nope").has_value());
    const std::string typed = R"(a "b" \c)";
    EXPECT_EQ(split_words("x " + quote_word(typed)), (std::vector<std::string>{"x", typed}));
    EXPECT_EQ(script_lines("# c\n\n  a b \r\nc\n"), (std::vector<std::string>{"a b", "c"}));
}

}  // namespace
}  // namespace retreat_spike_ui
