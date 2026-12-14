// The item grid rules against the frozen Rust build (migration/reference/values/grid_layout.json: every number equal
// as f32), and the ports of the tests of retreat_engine_api/src/ui_grid.rs.
#include "retreat_engine_api/ui_grid.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

namespace api = retreat::engine_api;
using Json = nlohmann::json;

Json golden() {
    std::ifstream file(RETREAT_GRID_LAYOUT_GOLDEN, std::ios::binary);
    EXPECT_TRUE(file.good()) << "cannot open " << RETREAT_GRID_LAYOUT_GOLDEN;
    return Json::parse(file);
}

std::uint32_t number(const Json& value) {
    return value.get<std::uint32_t>();
}

api::UiCell cell_of(const Json& value) {
    return {number(value[0]), number(value[1])};
}

api::UiGridView view_of(const Json& json) {
    api::UiGridView view;
    view.title = json["title"].get<std::string>();
    view.columns = number(json["columns"]);
    view.rows = number(json["rows"]);
    view.visible_rows = number(json["visible_rows"]);
    view.order = json["order"].get<std::int32_t>();
    view.footer = json["footer"].get<std::string>();
    view.drop_command = json["drop_command"].get<std::string>();
    if (!json["slots"].is_null()) {
        view.slots.emplace();
        for (const Json& slot : json["slots"]) {
            view.slots->push_back({.label = slot["label"].get<std::string>(),
                                   .x = number(slot["x"]),
                                   .y = number(slot["y"]),
                                   .size = cell_of(slot["size"])});
        }
    }
    for (const Json& item : json["items"]) {
        api::UiGridItem entry;
        entry.id = item["id"].get<std::string>();
        entry.x = number(item["x"]);
        entry.y = number(item["y"]);
        entry.size = cell_of(item["size"]);
        entry.rotated = item["rotated"].get<bool>();
        view.items.push_back(entry);
    }
    return view;
}

std::map<std::string, api::UiGridView> views_of(const Json& json) {
    std::map<std::string, api::UiGridView> views;
    for (const Json& view : json["views"]) {
        views.emplace(view["id"].get<std::string>(), view_of(view));
    }
    return views;
}

void expect_rect(const api::UiRect& actual, const Json& expected, const std::string& where) {
    EXPECT_EQ(actual.left, expected[0].get<float>()) << where;
    EXPECT_EQ(actual.top, expected[1].get<float>()) << where;
    EXPECT_EQ(actual.width, expected[2].get<float>()) << where;
    EXPECT_EQ(actual.height, expected[3].get<float>()) << where;
}

TEST(UiGridGolden, Layouts) {
    const Json json = golden();
    const auto views = views_of(json);
    ASSERT_GT(json["layouts"].size(), 50U);
    for (std::size_t index = 0; index < json["layouts"].size(); ++index) {
        const Json& expected = json["layouts"][index];
        const std::string where = "layout " + std::to_string(index);
        std::vector<api::GridViewRef> shown;
        for (const Json& id : expected["grids"]) {
            const auto found = views.find(id.get<std::string>());
            ASSERT_NE(found, views.end()) << where;
            shown.push_back({.id = found->first, .view = &found->second});
        }
        const api::UiVec2 viewport{expected["viewport"][0].get<float>(), expected["viewport"][1].get<float>()};
        const api::GridLayout layout = api::compute_grid_layout(shown, viewport, expected["reserved_top"].get<float>(),
                                                                expected["reserved_bottom"].get<float>());
        EXPECT_EQ(layout.cell, expected["cell"].get<float>()) << where;
        ASSERT_EQ(layout.windows.size(), expected["windows"].size()) << where;
        for (std::size_t w = 0; w < layout.windows.size(); ++w) {
            const api::GridWindowRect& window = layout.windows[w];
            const Json& want = expected["windows"][w];
            const std::string at = where + " " + window.grid;
            ASSERT_EQ(window.grid, want["grid"].get<std::string>()) << at;
            expect_rect(window.rect, want["rect"], at + " rect");
            expect_rect(window.title, want["title"], at + " title");
            expect_rect(window.cells, want["cells"], at + " cells");
            ASSERT_EQ(window.footer.has_value(), !want["footer"].is_null()) << at;
            if (window.footer) {
                expect_rect(*window.footer, want["footer"], at + " footer");
            }
            ASSERT_EQ(window.scrollbar.has_value(), !want["scrollbar"].is_null()) << at;
            if (window.scrollbar) {
                expect_rect(*window.scrollbar, want["scrollbar"], at + " scrollbar");
            }
            const api::UiGridView& view = views.at(window.grid);
            const std::uint32_t scroll = number(want["scroll_for_items"]);
            ASSERT_EQ(view.items.size(), want["items"].size()) << at;
            for (std::size_t i = 0; i < view.items.size(); ++i) {
                const api::UiRect rect = api::item_rect(view, window, layout.cell, scroll, view.items[i]);
                expect_rect(rect, want["items"][i]["rect"], at + " item " + view.items[i].id);
                expect_rect(api::tooltip_rect(rect, 3, viewport), want["items"][i]["tooltip_3_lines"],
                            at + " tooltip " + view.items[i].id);
            }
        }
    }
}

TEST(UiGridGolden, Queries) {
    const Json json = golden();
    const auto views = views_of(json);
    for (const Json& query : json["queries"]) {
        const std::string grid = query["grid"].get<std::string>();
        const api::UiGridView& view = views.at(grid);
        const api::GridLayout layout = api::compute_grid_layout({{.id = grid, .view = &view}}, {1280.0F, 720.0F}, 0.0F);
        const api::GridWindowRect& window = layout.windows.at(0);
        EXPECT_EQ(api::drop_command_line(view, "sword", 3, 4, true), query["drop_command_line"].get<std::string>());
        EXPECT_EQ(api::ui_text_width("Inventory", 16.0F), query["ui_text_width_Inventory_16"].get<float>());
        for (const Json& point : query["points"]) {
            const api::UiVec2 at{point["point"][0].get<float>(), point["point"][1].get<float>()};
            const std::uint32_t scroll = number(point["scroll"]);
            const std::string where = grid + " point " + std::to_string(at.x) + "," + std::to_string(at.y);
            const auto cell = api::cell_at(window, layout.cell, scroll, at);
            ASSERT_EQ(cell.has_value(), !point["cell_at"].is_null()) << where;
            if (cell) {
                EXPECT_EQ(*cell, cell_of(point["cell_at"])) << where;
            }
            const api::UiGridItem* item = api::item_at(view, window, layout.cell, scroll, at);
            ASSERT_EQ(item != nullptr, !point["item_at"].is_null()) << where;
            if (item != nullptr) {
                EXPECT_EQ(item->id, point["item_at"].get<std::string>()) << where;
            }
        }
        for (const Json& spot : query["spots"]) {
            const api::UiCell size = cell_of(spot["size"]);
            const std::string where = grid + " size " + std::to_string(size.x) + "x" + std::to_string(size.y);
            const auto free = api::first_free_spot(view, size);
            ASSERT_EQ(free.has_value(), !spot["first_free_spot"].is_null()) << where;
            if (free) {
                const Json& want = spot["first_free_spot"];
                EXPECT_EQ(*free, (api::FreeSpot{number(want[0]), number(want[1]), want[2].get<bool>()})) << where;
            }
            for (std::size_t y = 0; y < spot["fits_at_new_item"].size(); ++y) {
                std::string row;
                for (std::uint32_t x = 0; x < view.columns; ++x) {
                    row += api::fits_at(view, "new", size, x, static_cast<std::uint32_t>(y)) ? '1' : '0';
                }
                EXPECT_EQ(row, spot["fits_at_new_item"][y].get<std::string>()) << where << " row " << y;
            }
            for (const Json& drop : spot["drop_origin"]) {
                const auto origin = api::drop_origin(view, cell_of(drop["cell"]), cell_of(drop["grab"]), size);
                ASSERT_EQ(origin.has_value(), !drop["origin"].is_null()) << where;
                if (origin) {
                    EXPECT_EQ(*origin, cell_of(drop["origin"])) << where;
                }
            }
        }
    }
}

TEST(UiGridGolden, InvalidViews) {
    const Json json = golden();
    for (const Json& invalid : json["invalid_views"]) {
        const auto result = view_of(invalid["view"]).validate();
        // Overlapping items are the module's business: Rust accepts that case (null error).
        ASSERT_EQ(result.has_value(), invalid["error"].is_null()) << invalid.dump();
        if (result) {
            continue;
        }
        EXPECT_EQ(result.error(), invalid["error"].get<std::string>());
    }
}

api::UiGridItem item(std::string id, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
    api::UiGridItem entry;
    entry.id = std::move(id);
    entry.x = x;
    entry.y = y;
    entry.size = {w, h};
    return entry;
}

api::UiGridView bag(std::vector<api::UiGridItem> items, std::int32_t order = 1) {
    api::UiGridView view;
    view.title = "Bag";
    view.columns = 6;
    view.rows = 4;
    view.items = std::move(items);
    view.drop_command = "bag.put";
    view.order = order;
    return view;
}

api::UiGridView slots() {
    api::UiGridView view = bag({item("helm", 0, 0, 2, 2)}, 0);
    view.columns = 4;
    view.drop_command = "equipment.put";
    view.slots = {
        {{.label = "Head", .x = 1, .y = 0, .size = {2, 2}}, {.label = "Hand", .x = 0, .y = 2, .size = {2, 2}}}};
    return view;
}

TEST(UiGridRules, AnItemFitsOnFreeCellsInsideTheGridOnly) {
    const api::UiGridView view = bag({item("sword", 0, 0, 1, 3), item("ring", 3, 1, 1, 1)});
    EXPECT_TRUE(api::fits_at(view, "new", {2, 2}, 1, 0));
    EXPECT_FALSE(api::fits_at(view, "new", {2, 2}, 2, 0)) << "overlaps the ring";
    EXPECT_FALSE(api::fits_at(view, "new", {2, 2}, 5, 0)) << "leaves the grid";
    EXPECT_TRUE(api::fits_at(view, "sword", {1, 3}, 0, 1)) << "an item never blocks itself";
}

TEST(UiGridRules, ASlotTakesOneItem) {
    const api::UiGridView view = slots();
    EXPECT_FALSE(api::fits_at(view, "other", {1, 1}, 0, 0)) << "the head slot holds the helm";
    EXPECT_TRUE(api::fits_at(view, "helm", {1, 1}, 0, 0));
    EXPECT_TRUE(api::fits_at(view, "other", {1, 3}, 1, 0));
    EXPECT_FALSE(api::fits_at(view, "other", {1, 1}, 2, 0)) << "no third slot";
}

TEST(UiGridRules, RotationSwapsTheCoveredCellsAndTurnsTheGrab) {
    api::UiGridDrag drag{
        .grid = "bag", .item = "sword", .size = {1, 3}, .rotated = false, .grab = {0, 2}, .target = std::nullopt};
    drag.rotate();
    EXPECT_EQ(drag.drawn_size(), (api::UiCell{3, 1}));
    EXPECT_EQ(drag.grab, (api::UiCell{0, 0})) << "the bottom cell turns to the left end";
    drag.rotate();
    EXPECT_EQ(drag.drawn_size(), (api::UiCell{1, 3}));
}

TEST(UiGridRules, ARemovedItemEndsItsDragAndHover) {
    api::UiGrids grids;
    grids.set_view("bag", bag({item("sword", 0, 0, 1, 3)}));
    ASSERT_TRUE(grids.start_drag("bag", "sword", {5, 5}));
    EXPECT_EQ(grids.drag().value_or(api::UiGridDrag{}).grab, (api::UiCell{0, 2})) << "the grab stays on the item";
    grids.set_hovered(std::pair<std::string, std::string>{"bag", "sword"});
    grids.set_view("bag", bag({}));
    EXPECT_FALSE(grids.drag());
    EXPECT_FALSE(grids.hovered());
}

TEST(UiGridRules, ErrorsNameWhatIsShown) {
    api::UiGrids grids;
    grids.set_view("bag", bag({}));
    EXPECT_EQ(grids.set_scroll("chest", 1).error(), "grid window `chest` is not shown; shown windows: [\"bag\"]");
    EXPECT_EQ(grids.start_drag("bag", "sword", {0, 0}).error(), "window `bag` shows no item `sword`");
}

TEST(UiGridRules, QuickMoveTakesTheFirstWindowWithRoom) {
    api::UiGrids grids;
    grids.set_view("bag", bag({item("sword", 0, 0, 1, 3)}));
    EXPECT_EQ(grids.quick_move_line("bag", "sword").error(),
              "no other cell window is shown to move `sword` from `bag` into");
    api::UiGridView chest = bag({item("gem", 0, 0, 1, 1)}, 2);
    chest.drop_command = "chest.put";
    grids.set_view("chest", chest);
    EXPECT_EQ(grids.quick_move_line("bag", "sword").value(), "chest.put sword 1 0 0");
    grids.set_view("gear", slots());
    EXPECT_EQ(grids.quick_move_line("gear", "helm").error(),
              "window `gear` is a slot window; quick move works between cell windows");
    chest.items = {item("wall", 0, 0, 6, 4)};
    grids.set_view("chest", chest);
    EXPECT_EQ(grids.quick_move_line("bag", "sword").error(), "no other cell window has room for `sword`");
}

}  // namespace
