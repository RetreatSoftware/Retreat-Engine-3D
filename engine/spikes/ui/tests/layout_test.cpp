// Ports of the layout and stacking tests of crates/retreat_engine_api/src/ui_panel.rs.
#include "layout.hpp"

#include <gtest/gtest.h>

namespace retreat_spike_ui {
namespace {

constexpr Vec2 wide{.x = 1280.0F, .y = 720.0F};

Panel panel(const std::string& id, PanelAnchor anchor, PanelDirection direction, int entries) {
    Panel out;
    out.id = id;
    out.anchor = anchor;
    out.direction = direction;
    for (int i = 0; i < entries; ++i) {
        out.entries.push_back({.id = "e" + std::to_string(i), .label = "label", .command_line = "cmd"});
    }
    return out;
}

TEST(PanelLayoutTest, RowButtonsShareTheWidthUpToTheMaximum) {
    const PanelLayout layout = compute_panel_layout(panel("a", PanelAnchor::TopLeft, PanelDirection::Row, 3), wide);
    ASSERT_EQ(layout.buttons.size(), 3U);
    EXPECT_EQ(layout.buttons[0].rect.width, ROW_MAX_BUTTON_WIDTH);
    EXPECT_EQ(layout.buttons[0].rect.left, PANEL_MARGIN);
    EXPECT_EQ(layout.buttons[1].rect.left, PANEL_MARGIN + ROW_MAX_BUTTON_WIDTH + PANEL_GAP);
}

TEST(PanelLayoutTest, HidingAButtonReflowsTheRest) {
    Panel shown = panel("a", PanelAnchor::TopLeft, PanelDirection::Column, 3);
    shown.entries[1].hidden = true;
    const PanelLayout layout = compute_panel_layout(shown, wide);
    ASSERT_EQ(layout.buttons.size(), 2U);
    EXPECT_EQ(layout.buttons[1].rect.top, layout.buttons[0].rect.top + BUTTON_HEIGHT + PANEL_GAP);
}

TEST(PanelLayoutTest, ShortViewShrinksAColumnDownToTheMinimum) {
    const Panel many = panel("a", PanelAnchor::TopLeft, PanelDirection::Column, 20);
    EXPECT_EQ(compute_panel_layout(many, {400.0F, 100.0F}).buttons[0].rect.height, MIN_BUTTON_HEIGHT);
}

TEST(PanelStackTest, PanelsAtOneCornerStackInIdOrderAndHiddenOnesTakeNoPlace) {
    std::vector<Panel> panels{panel("c_third", PanelAnchor::TopLeft, PanelDirection::Column, 1),
                              panel("a_first", PanelAnchor::TopLeft, PanelDirection::Column, 1),
                              panel("b_second", PanelAnchor::TopLeft, PanelDirection::Column, 1),
                              panel("d_right", PanelAnchor::TopRight, PanelDirection::Column, 1)};
    panels[2].visible = false;
    const auto layouts = stack_panels(panels, wide);
    ASSERT_EQ(layouts.size(), 3U);
    EXPECT_EQ(layouts[0].panel, "a_first");
    EXPECT_EQ(layouts[1].panel, "c_third");
    EXPECT_EQ(layouts[1].buttons[0].rect.top, PANEL_MARGIN + BUTTON_HEIGHT + PANEL_GAP);
    EXPECT_EQ(layouts[2].buttons[0].rect.top, PANEL_MARGIN);
}

TEST(KeyLabelTest, PlaceholdersAreFilledAtDrawTime) {
    const auto name = [](const std::string& action) { return action == "extract" ? std::string{"E"} : "?"; };
    EXPECT_EQ(fill_key_labels("Extract [{key:extract}] ({key:extract})", name), "Extract [E] (E)");
    EXPECT_EQ(key_label_actions("{key:a} and {key:b}"), (std::vector<std::string>{"a", "b"}));
}

}  // namespace
}  // namespace retreat_spike_ui
