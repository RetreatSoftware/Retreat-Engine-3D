// Ports of sandbox/src/toolbar.rs, hud_boxes.rs, ui_theme_demo.rs and the menu module's panel. Buttons whose Rust
// commands need what C++ does not have yet (boxes, shaders) count their presses instead.
#include "ui_demo.hpp"

#include <cstdint>
#include <expected>
#include <format>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_api/ui_theme.hpp"
#include "retreat_engine_ui/ui.hpp"

namespace sandbox {
namespace {

namespace api = retreat::engine_api;
using api::HudAnchor;
using api::HudKind;
using api::SrgbColor;
using api::UiFrameArt;
using api::UiFrameLook;
using api::UiTheme;

struct ButtonPresses {
    std::uint32_t count = 0;
};

api::CommandResult demo_press(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    ++world.resource<ButtonPresses>().count;
    return api::CommandOutcome::proceed();
}

api::CommandResult assert_presses(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::uint32_t>(0, "n");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const std::uint32_t actual = world.resource<const ButtonPresses>().count;
    if (actual != *expected) {
        return std::unexpected(args.failure(std::format("demo buttons ran {} times, expected {}", actual, *expected)));
    }
    return api::CommandOutcome::proceed();
}

api::CommandResult menu_toggle(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    auto& panels = world.resource<api::UiPanels>();
    if (const auto set = panels.set_visible("pause_menu", !panels.is_visible("pause_menu")); !set) {
        return std::unexpected(args.failure(set.error()));
    }
    return api::CommandOutcome::proceed();
}

constexpr auto bronze = SrgbColor::bytes(0x8a, 0x6a, 0x3b);
constexpr auto gold = SrgbColor::bytes(0xc9, 0xa3, 0x5a);
constexpr auto dark = SrgbColor::bytes(0x0b, 0x08, 0x06);

UiFrameLook wood_frame(float alpha) {
    UiFrameLook look;
    look.fill = SrgbColor::bytes(0x2a, 0x21, 0x19).with_alpha(alpha);
    look.fill_bottom = SrgbColor::bytes(0x1a, 0x13, 0x0e).with_alpha(alpha);
    look.border = bronze;
    look.border_width = 2.0F;
    look.outline = dark;
    look.outline_width = 1.0F;
    look.radius = 3.0F;
    look.shadow = SrgbColor(0.0F, 0.0F, 0.0F, 0.6F);
    look.header = SrgbColor::bytes(0x3a, 0x2c, 0x1f);
    return look;
}

UiTheme demo_theme() {
    UiTheme theme;
    theme.title_font = "fonts/Cinzel.ttf";
    theme.body_font = "fonts/AlegreyaSans-Medium.ttf";
    theme.title_weight = 700.0F;
    theme.title_color = SrgbColor::bytes(0xe8, 0xc8, 0x77);
    theme.title_size = 20.0F;
    theme.corner_title_size = 17.0F;
    theme.text_color = SrgbColor::bytes(0xe6, 0xdc, 0xc8);
    theme.text_shadow = SrgbColor(0.0F, 0.0F, 0.0F, 0.85F);
    theme.menu = wood_frame(0.96F);
    theme.window = wood_frame(0.96F);
    theme.tooltip = UiFrameLook::flat(SrgbColor::bytes(0x15, 0x10, 0x0c).with_alpha(0.97F));
    theme.tooltip.border_width = 2.0F;
    theme.tooltip.border = bronze;
    theme.tooltip.radius = 3.0F;

    auto& button = theme.button;
    button.fill = SrgbColor::bytes(0x4a, 0x38, 0x26);
    button.hovered = SrgbColor::bytes(0x5e, 0x48, 0x30);
    button.pressed = SrgbColor::bytes(0x24, 0x1a, 0x12);
    button.fill_bottom = SrgbColor::bytes(0x2e, 0x22, 0x18);
    button.border = bronze;
    button.border_hovered = gold;
    button.border_width = 1.0F;
    button.radius = 2.0F;
    button.text = SrgbColor::bytes(0xf0, 0xe2, 0xc0);
    button.text_size = 16.0F;
    button.title_font = true;

    auto& field = theme.field;
    field.fill = SrgbColor::bytes(0x15, 0x10, 0x0c);
    field.focused = SrgbColor::bytes(0x22, 0x19, 0x11);
    field.border = SrgbColor::bytes(0x5a, 0x44, 0x26);
    field.focused_border = gold;
    field.border_width = 1.0F;
    field.radius = 2.0F;
    field.text = theme.text_color;
    field.placeholder = SrgbColor::bytes(0x9c, 0x8f, 0x7a);

    auto& grid = theme.grid;
    grid.cell = SrgbColor::bytes(0x1a, 0x14, 0x0f);
    grid.line = SrgbColor::bytes(0x3e, 0x30, 0x22);
    grid.slot = grid.cell;
    grid.slot_border = SrgbColor::bytes(0x5a, 0x44, 0x26);
    grid.slot_border_width = 1.0F;
    grid.slot_label = field.placeholder;
    grid.footer = theme.title_color;
    grid.scroll_track = field.fill;
    grid.scroll_thumb = bronze;
    grid.item_fill_alpha = 0.3F;
    grid.item_border_width = 2.0F;
    grid.tooltip_border_from_title = true;

    auto& hud = theme.hud;
    hud.panel_tint = SrgbColor::bytes(0x1e, 0x17, 0x12);
    hud.panel_min_alpha = 0.8F;
    hud.panel_border = bronze.with_alpha(0.7F);
    hud.panel_border_width = 1.0F;
    hud.panel_radius = 3.0F;
    hud.box_background = SrgbColor::bytes(0x15, 0x10, 0x0c).with_alpha(0.85F);
    hud.bar_border = bronze;
    hud.bar_border_width = 1.0F;
    hud.bar_radius = 2.0F;
    hud.bar_shine = SrgbColor(1.0F, 1.0F, 1.0F, 0.18F);
    hud.bar_text = SrgbColor::bytes(0xf4, 0xec, 0xd8);
    hud.map_border = bronze;
    hud.map_border_width = 3.0F;
    hud.box_outline = dark;
    hud.box_outline_width = 1.0F;
    hud.badge_fill = SrgbColor::bytes(0x2a, 0x21, 0x19);
    hud.badge_border = gold;
    hud.badge_border_width = 2.0F;
    hud.badge_text_share = 0.42F;

    theme.loading.fill = SrgbColor::bytes(0x12, 0x0d, 0x09);
    theme.loading.text = theme.title_color;
    theme.loading.text_size = 30.0F;
    return theme;
}

UiTheme art_theme() {
    UiTheme theme = demo_theme();
    theme.button.radius = 3.0F;
    auto& art = theme.art;
    art.menu = UiFrameArt("ui/window.png", 12.0F);
    art.window = UiFrameArt("ui/window.png", 12.0F);
    art.header = UiFrameArt("ui/header.png", 12.0F);
    art.tooltip = UiFrameArt("ui/tooltip.png", 10.0F);
    art.button = UiFrameArt("ui/button.png", 8.0F);
    art.button_hovered = UiFrameArt("ui/button_hovered.png", 8.0F);
    art.button_pressed = UiFrameArt("ui/button_pressed.png", 8.0F);
    art.cell = UiFrameArt("ui/cell.png", 5.0F);
    art.slot = UiFrameArt("ui/slot.png", 8.0F);
    art.hud_panel = UiFrameArt("ui/hud_panel.png", 8.0F);
    art.stack = UiFrameArt("ui/stack.png", 6.0F);
    art.bar_fill = UiFrameArt("ui/bar_fill.png", 0.0F);
    art.badge = UiFrameArt("ui/badge.png", 9.0F);
    art.map = UiFrameArt("ui/map.png", 22.0F);
    return theme;
}

// `sandbox.ui_theme <demo|art|default>`.
api::CommandResult ui_theme_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "demo|art|default");
    if (!name) {
        return std::unexpected(name.error());
    }
    if (*name != "demo" && *name != "art" && *name != "default") {
        return std::unexpected(args.failure("expected `demo`, `art` or `default`, got `" + *name + "`"));
    }
    world.resource<UiTheme>() = *name == "demo" ? demo_theme() : *name == "art" ? art_theme() : UiTheme{};
    return api::CommandOutcome::proceed();
}

void add_panels(api::App& app) {
    api::register_panel(app,
                        {.id = "toolbar",
                         .title = std::nullopt,
                         .anchor = api::PanelAnchor::TopLeft,
                         .direction = api::PanelDirection::Row,
                         .entries = {{.id = "drop_box", .label = "Drop box", .command_line = "sandbox.demo_press"},
                                     {.id = "reset", .label = "Reset boxes", .command_line = "sandbox.demo_press"},
                                     {.id = "stripes", .label = "Stripes", .command_line = "sandbox.demo_press"},
                                     {.id = "checker", .label = "Checker floor", .command_line = "sandbox.demo_press"}},
                         .visible = true});
    api::register_panel(app, {.id = "pause_menu",
                              .title = "Paused",
                              .anchor = api::PanelAnchor::Center,
                              .direction = api::PanelDirection::Column,
                              .entries = {{.id = "resume", .label = "Resume", .command_line = "menu.toggle"},
                                          {.id = "reset", .label = "Reset boxes", .command_line = "sandbox.demo_press"},
                                          {.id = "quit", .label = "Quit", .command_line = "quit"}},
                              .visible = false});
    api::register_panel(app, {.id = "demo_test",
                              .title = "Debug",
                              .anchor = api::PanelAnchor::TopRight,
                              .direction = api::PanelDirection::Column,
                              .entries = {{.id = "ping", .label = "Ping", .command_line = "sandbox.demo_press"}},
                              .visible = true});
    api::register_action(app,
                         {.id = "menu_toggle", .command_line = "menu.toggle", .default_keys = {api::InputKey::Escape}});
}

void add_hud(api::App& app) {
    const HudKind bar = HudKind::bar(320.0F, 18.0F);
    const auto add = [&app](const char* id, HudAnchor anchor, HudKind kind) {
        api::register_hud_widget(app, {.id = id, .anchor = anchor, .kind = std::move(kind), .visible = false});
    };
    add("demo_stack_0_level", HudAnchor::BottomLeft, HudKind::badge(44.0F, "demo_vitals"));
    add("demo_stack_1_xp", HudAnchor::BottomLeft, HudKind::bar(220.0F, 5.0F, "demo_vitals"));
    add("demo_stack_2_mana", HudAnchor::BottomLeft, HudKind::bar(220.0F, 9.0F, "demo_vitals"));
    add("demo_stack_3_health", HudAnchor::BottomLeft, HudKind::bar(220.0F, 16.0F, "demo_vitals"));
    add("demo_bar_a", HudAnchor::BottomCenter, bar);
    add("demo_bar_b", HudAnchor::BottomCenter, bar);
    add("demo_map", HudAnchor::BottomRight, HudKind::map(200.0F));
    add("demo_text", HudAnchor::Center, HudKind::text(20.0F));
    add("demo_cross", HudAnchor::Center, HudKind::crosshair(16.0F));
}

}  // namespace

void install_ui_demo(api::App& app) {
    app.insert_resource(ButtonPresses{});
    app.world().resource<retreat::engine_ui::UiAssetFolder>().path = RETREAT_SANDBOX_ASSETS;
    api::register_command(app, "sandbox.demo_press", "sandbox.demo_press", &demo_press);
    api::register_command(app, "assert.sandbox_demo_presses", "assert.sandbox_demo_presses <n>", &assert_presses);
    api::register_command(app, "menu.toggle", "menu.toggle", &menu_toggle);
    api::register_command(app, "sandbox.ui_theme", "sandbox.ui_theme <demo|art|default>", &ui_theme_command);
    add_panels(app);
    add_hud(app);
}

}  // namespace sandbox
