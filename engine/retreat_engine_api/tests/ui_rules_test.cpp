// UI contract rules. Ported from the unit tests of the Rust ui_panel.rs, ui_hud.rs, ui_theme.rs and ui_art.rs (the
// layouts themselves are compared exactly in ui_golden_test.cpp).
#include <gtest/gtest.h>

#include <limits>

#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_api/ui_theme.hpp"

namespace {

namespace api = retreat::engine_api;

constexpr api::UiVec2 wide{1280.0F, 720.0F};

api::UiPanel menu() {
    api::UiPanel panel;
    panel.id = "menu";
    panel.visible = true;
    panel.entries = {{.id = "a", .label = "A", .command_line = "x.a"},
                     {.id = "b", .label = "B", .command_line = "x.b"},
                     {.id = "c", .label = "C", .command_line = "x.c 1"}};
    return panel;
}

api::UiTextField name_field() {
    api::UiTextField field;
    field.id = "name";
    field.max_chars = 5;
    field.submit_command = "login.name";
    return field;
}

TEST(UiPanels, HidingAnEntryReflowsAndShowingRestoresIt) {
    api::UiPanels panels;
    panels.add(menu());
    ASSERT_TRUE(panels.hide_entry("menu", "b"));
    const auto layouts = panels.layouts(wide);
    ASSERT_EQ(layouts.size(), 1U);
    ASSERT_EQ(layouts[0].second.buttons.size(), 2U);
    EXPECT_EQ(layouts[0].second.buttons[1].id, "c");
    EXPECT_EQ(layouts[0].second.buttons[1].rect.left, api::panel_margin + api::row_max_button_width + api::panel_gap);
    ASSERT_TRUE(panels.show_entry("menu", "b"));
    EXPECT_EQ(panels.visible_entries("menu").size(), 3U);
    EXPECT_EQ(panels.entry("menu", "c")->command_line, "x.c 1");
}

TEST(UiPanels, ErrorsNameWhatExists) {
    api::UiPanels panels;
    panels.add(menu());
    EXPECT_EQ(panels.set_visible("nope", true).error(), "no panel `nope`; panels: menu");
    EXPECT_EQ(panels.hide_entry("menu", "d").error(), "panel `menu` has no entry `d`; entries: a, b, c");
    EXPECT_EQ(panels.insert_entry("menu", std::nullopt, {.id = "a", .label = "A", .command_line = "x"}).error(),
              "panel `menu` already has an entry `a`");
    EXPECT_EQ(panels.text_field("menu", "name").error(), "panel `menu` has no text field `name`; text fields: none");
}

TEST(UiPanels, ACoveredPanelIsVisibleButNotDrawnAndEntriesCanBeInserted) {
    api::UiPanels panels;
    panels.add(menu());
    ASSERT_TRUE(panels.set_covered("menu", true));
    EXPECT_TRUE(panels.is_visible("menu"));
    EXPECT_FALSE(panels.is_drawn("menu"));
    EXPECT_TRUE(panels.layouts(wide).empty());
    ASSERT_TRUE(panels.insert_entry("menu", "b", {.id = "n", .label = "N", .command_line = "x.n"}));
    EXPECT_EQ(panels.visible_entries("menu")[1].id, "n");
}

TEST(UiPanels, DebugPanelsAreDrawnOnlyWithDebugOn) {
    api::UiPanels panels;
    api::UiPanel panel = menu();
    panel.id = "health_test";
    panels.add(panel);
    EXPECT_FALSE(panels.is_drawn("health_test"));
    panels.set_debug_shown(true);
    EXPECT_TRUE(panels.is_drawn("health_test"));
}

TEST(UiPanels, BadRegistrationsAreFatal) {
    api::UiPanels panels;
    panels.add(menu());
    EXPECT_THROW(panels.add(menu()), api::FatalError);
    api::UiPanel repeated = menu();
    repeated.id = "other";
    repeated.entries[1].id = "a";
    EXPECT_THROW(panels.add(repeated), api::FatalError);
    api::UiTextField clash = name_field();
    clash.id = "a";
    EXPECT_THROW(panels.add_text_fields("menu", {clash}), api::FatalError);
    EXPECT_THROW(panels.add_text_fields("menu", {name_field(), name_field()}), api::FatalError);
    EXPECT_THROW(panels.add_text_fields("missing", {name_field()}), api::FatalError);
}

TEST(UiPanels, FieldsAreListedAndUnknownCommandsAreFound) {
    api::UiPanels panels;
    panels.add(menu());
    api::UiTextField field = name_field();
    field.empty_submit_line = "login.hint";
    panels.add_text_fields("menu", {field});
    EXPECT_EQ(panels.text_field("menu", "name")->max_chars, 5U);
    const auto unknown = panels.entries_with_unknown_commands(
        [](std::string_view command) { return command == "x.a" || command == "x.b" || command == "x.c"; });
    ASSERT_EQ(unknown.size(), 2U);
    EXPECT_EQ(unknown[0].first, "menu/name");
    EXPECT_EQ(unknown[1].first, "menu/name (empty submit)");
    api::UiTextFields texts;
    EXPECT_EQ(texts.text("menu", "name"), "");
    texts.texts[{"menu", "name"}] = "bob";
    EXPECT_EQ(texts.text("menu", "name"), "bob");
    EXPECT_FALSE(texts.is_typing());
    EXPECT_FALSE(api::text_field_submit_line(name_field(), "   ").has_value());
}

api::HudWidget widget(std::string id, api::HudAnchor anchor, api::HudKind kind) {
    api::HudWidget out;
    out.id = std::move(id);
    out.anchor = anchor;
    out.kind = std::move(kind);
    out.visible = true;
    return out;
}

TEST(UiHud, FillsAreClampedAndOnlyBarsTakeThem) {
    api::UiHud hud;
    hud.add(widget("health", api::HudAnchor::BottomLeft, api::HudKind::bar(100.0F, 10.0F)));
    hud.add(widget("line", api::HudAnchor::TopLeft, api::HudKind::text(16.0F)));
    ASSERT_TRUE(hud.set_fill("health", 2.0F));
    EXPECT_EQ(hud.widget("health")->fill, 1.0F);
    ASSERT_TRUE(hud.set_fill("health", std::numeric_limits<float>::quiet_NaN()));
    EXPECT_EQ(hud.widget("health")->fill, 0.0F);
    EXPECT_EQ(hud.set_fill("line", 1.0F).error(), "HUD widget `line` is not a bar");
    EXPECT_EQ(hud.set_map("line", {}).error(), "HUD widget `line` is not a map");
    EXPECT_EQ(hud.set_text("nope", "x").error(), "no HUD widget `nope`; widgets: health, line");
}

TEST(UiHud, AHiddenBarLeavesNoGapInItsStackAndABadgeNeedsABar) {
    api::UiHud hud;
    hud.add(widget("badge", api::HudAnchor::BottomLeft, api::HudKind::badge(40.0F, "s")));
    hud.add(widget("one", api::HudAnchor::BottomLeft, api::HudKind::bar(100.0F, 10.0F, "s")));
    hud.add(widget("two", api::HudAnchor::BottomLeft, api::HudKind::bar(100.0F, 10.0F, "s")));
    const auto both = api::compute_hud_layout(hud.widgets(), wide, {});
    ASSERT_EQ(both.size(), 2U);
    EXPECT_EQ(both[1].rect.height, 20.0F + api::hud_stack_gap + 2.0F * api::hud_stack_inset);
    ASSERT_TRUE(hud.set_visible("two", false));
    const auto one = api::compute_hud_layout(hud.widgets(), wide, {});
    ASSERT_EQ(one.size(), 2U);
    EXPECT_EQ(one[1].rect.height, 10.0F + 2.0F * api::hud_stack_inset);
    ASSERT_TRUE(hud.set_visible("one", false));
    EXPECT_TRUE(api::compute_hud_layout(hud.widgets(), wide, {}).empty());
}

TEST(UiHud, TwoBadgesCannotNameOneStackAndIdsAreUnique) {
    api::UiHud hud;
    hud.add(widget("a", api::HudAnchor::TopLeft, api::HudKind::badge(40.0F, "s")));
    EXPECT_THROW(hud.add(widget("b", api::HudAnchor::TopLeft, api::HudKind::badge(40.0F, "s"))), api::FatalError);
    EXPECT_THROW(hud.add(widget("a", api::HudAnchor::TopLeft, api::HudKind::text(10.0F))), api::FatalError);
}

TEST(UiTheme, TheDefaultIsValidAndNeedsNoFiles) {
    const api::UiTheme theme;
    EXPECT_TRUE(theme.problems().empty());
    EXPECT_TRUE(theme.font_paths().empty());
    EXPECT_TRUE(theme.art.image_paths().empty());
    EXPECT_EQ(api::hud_panel_fill({1.0F, 0.0F, 0.0F, 0.2F}, theme.hud), api::SrgbColor(1.0F, 0.0F, 0.0F, 0.2F));
}

TEST(UiTheme, ProblemsNameTheField) {
    api::UiTheme theme;
    theme.title_font = "fonts/a.woff";
    theme.title_weight = 1000.0F;
    theme.button.text_size = 0.0F;
    theme.grid.item_fill_alpha = 2.0F;
    theme.hud.badge_text_share = 0.0F;
    theme.art.button = api::UiFrameArt("ui/button.jpg", 4.0F);
    theme.art.badge = api::UiFrameArt("../badge.png", 4.0F);
    theme.art.stack = api::UiFrameArt("ui/stack.png", -1.0F);
    const auto problems = theme.problems();
    ASSERT_EQ(problems.size(), 8U);
    EXPECT_NE(problems[0].find("title_font"), std::string::npos);
    EXPECT_NE(problems[1].find("title_weight must be 100 to 900, got 1000"), std::string::npos);
    EXPECT_NE(problems[5].find("art.button"), std::string::npos);
    EXPECT_NE(problems[6].find("art.stack slice must be 0 or more"), std::string::npos);
    EXPECT_NE(problems[7].find("art.badge"), std::string::npos);
}

TEST(UiTheme, ImagePathsAreListedOnceInPartOrder) {
    api::UiArt art;
    art.window = api::UiFrameArt("ui/frame.png", 12.0F);
    art.menu = api::UiFrameArt("ui/frame.png", 12.0F);
    art.cell = api::UiFrameArt("ui/cell.png", 4.0F);
    EXPECT_EQ(art.image_paths(), (std::vector<std::string>{"ui/frame.png", "ui/cell.png"}));
}

TEST(UiTheme, TintItemColorsAndTooltipBorder) {
    api::UiTheme theme;
    theme.hud.panel_tint = api::SrgbColor(0.5F, 0.4F, 0.3F);
    theme.hud.panel_min_alpha = 0.8F;
    EXPECT_EQ(api::hud_panel_fill({0.0F, 0.0F, 0.0F, 0.2F}, theme.hud), api::SrgbColor(0.5F, 0.4F, 0.3F, 0.8F));
    EXPECT_EQ(api::hud_panel_fill({0.0F, 0.0F, 0.0F, 0.9F}, theme.hud).a, 0.9F);
    theme.grid.item_fill_alpha = 0.5F;
    theme.grid.item_border_width = 2.0F;
    const auto [fill, border] = api::item_tile_colors({1.0F, 0.0F, 0.0F, 1.0F}, theme.grid, 0.5F);
    EXPECT_EQ(fill.a, 0.25F);
    EXPECT_EQ(border.a, 0.5F);
    const api::SrgbColor blue(0.0F, 0.0F, 1.0F);
    EXPECT_EQ(api::tooltip_border(blue, theme), theme.tooltip.border);
    theme.grid.tooltip_border_from_title = true;
    EXPECT_EQ(api::tooltip_border(blue, theme), blue);
}

}  // namespace
