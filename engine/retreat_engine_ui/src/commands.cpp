// The UI's commands: ids, usages and error texts of ui_panels.rs, ui_hud.rs, ui_hud_boxes.rs and ui_theme.rs.
#include <array>
#include <cmath>
#include <format>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/float_text.hpp"
#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_ui/view.hpp"
#include "state.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::HudState;
using engine_api::SrgbColor;
using engine_api::UiHud;
using engine_api::UiPanels;
using engine_api::UiVec2;
using engine_api::World;

template <class T>
using Parsed = std::expected<T, CommandError>;

constexpr float map_marker_tolerance = 0.02F;

std::unexpected<CommandError> failed(const CommandArgs& args, std::string_view message) {
    return std::unexpected(args.failure(message));
}

CommandResult done(const CommandArgs& args, const std::expected<void, std::string>& changed) {
    if (!changed) {
        return failed(args, changed.error());
    }
    return CommandOutcome::proceed();
}

// Exactly `count` words.
Parsed<std::vector<std::string>> words(const CommandArgs& args, std::size_t count) {
    if (const auto counted = args.expect_count(count); !counted) {
        return std::unexpected(counted.error());
    }
    std::vector<std::string> values;
    for (std::size_t i = 0; i < count; ++i) {
        auto value = args.parse<std::string>(i, "argument");
        if (!value) {
            return std::unexpected(value.error());
        }
        values.push_back(*std::move(value));
    }
    return values;
}

// The words from `from` on, joined by one space.
std::string joined(const CommandArgs& args, std::size_t from) {
    std::string text;
    for (const std::string& word : args.rest(from)) {
        text += (text.empty() ? "" : " ") + word;
    }
    return text;
}

std::string_view shown_word(bool shown) {
    return shown ? "shown" : "hidden";
}

template <bool visible>
CommandResult panel_visibility(World& world, const CommandArgs& args) {
    const auto values = words(args, 1);
    if (!values) {
        return std::unexpected(values.error());
    }
    return done(args, world.resource<UiPanels>().set_visible((*values)[0], visible));
}

CommandResult hide_entry(World& world, const CommandArgs& args) {
    const auto values = words(args, 2);
    if (!values) {
        return std::unexpected(values.error());
    }
    return done(args, world.resource<UiPanels>().hide_entry((*values)[0], (*values)[1]));
}

CommandResult show_entry(World& world, const CommandArgs& args) {
    const auto values = words(args, 2);
    if (!values) {
        return std::unexpected(values.error());
    }
    return done(args, world.resource<UiPanels>().show_entry((*values)[0], (*values)[1]));
}

// A click without a pointer: the entry's command line runs on this frame's Update.
CommandResult press(World& world, const CommandArgs& args) {
    const auto values = words(args, 2);
    if (!values) {
        return std::unexpected(values.error());
    }
    const std::string& panel = (*values)[0];
    const std::string& entry = (*values)[1];
    const auto& panels = world.resource<const UiPanels>();
    if (const auto found = panels.entry(panel, entry); !found) {
        return failed(args, found.error());
    }
    auto& state = world.resource<UiState>();
    const bool drawn = state.runtime != nullptr;
    bool shown = false;
    if (drawn ? panels.is_drawn(panel) : panels.is_visible(panel)) {
        for (const engine_api::UiButtonEntry& visible : panels.visible_entries(panel)) {
            shown = shown || visible.id == entry;
        }
    }
    if (!shown) {
        return failed(args, std::format("button `{}` of panel `{}` is not shown (the panel or the entry is hidden{})",
                                        entry, panel, drawn ? ", or the UI is not built yet" : ""));
    }
    state.presses.emplace_back(panel, entry);
    return CommandOutcome::proceed();
}

CommandResult list(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(0); !counted) {
        return std::unexpected(counted.error());
    }
    const auto& panels = world.resource<const UiPanels>();
    for (const std::string& id : panels.ids()) {
        std::string entries;
        for (const engine_api::UiButtonEntry& entry : panels.visible_entries(id)) {
            entries += (entries.empty() ? "" : ", ") + entry.id;
        }
        engine_core::log_info(
            world, std::format("ui panel `{}`: {}, entries [{}]", id, shown_word(panels.is_visible(id)), entries));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_panel_state(World& world, const CommandArgs& args) {
    const auto values = words(args, 2);
    if (!values) {
        return std::unexpected(values.error());
    }
    const std::string& panel = (*values)[0];
    const std::string& word = (*values)[1];
    if (word != "shown" && word != "hidden") {
        return failed(args, std::format("`{}` is not shown or hidden", word));
    }
    const auto& panels = world.resource<const UiPanels>();
    if (panels.panel(panel) == nullptr) {
        std::string ids;
        for (const std::string& id : panels.ids()) {
            ids += std::format("{}\"{}\"", ids.empty() ? "" : ", ", id);
        }
        return failed(args, std::format("there is no panel `{}`; panels: [{}]", panel, ids));
    }
    const bool shown = panels.is_visible(panel);
    if (shown != (word == "shown")) {
        return failed(args, std::format("panel `{}` is {}", panel, shown_word(shown)));
    }
    return CommandOutcome::proceed();
}

CommandResult toggle_debug(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(0); !counted) {
        return std::unexpected(counted.error());
    }
    auto& panels = world.resource<UiPanels>();
    panels.set_debug_shown(!panels.debug_shown());
    return CommandOutcome::proceed();
}

CommandResult assert_debug(World& world, const CommandArgs& args) {
    const auto values = words(args, 1);
    if (!values) {
        return std::unexpected(values.error());
    }
    const std::string& word = (*values)[0];
    if (word != "shown" && word != "hidden") {
        return failed(args, std::format("expected `shown` or `hidden`, got `{}`", word));
    }
    const bool shown = world.resource<const UiPanels>().debug_shown();
    if (shown != (word == "shown")) {
        return failed(args, std::format("debug panels are {}, expected {}", shown_word(shown), word));
    }
    return CommandOutcome::proceed();
}

// ---- HUD ----

Parsed<const HudState*> widget(World& world, const CommandArgs& args) {
    const auto id = args.parse<std::string>(0, "widget");
    if (!id) {
        return std::unexpected(id.error());
    }
    const HudState* state = world.resource<UiHud>().widget(*id);
    if (state == nullptr) {
        return failed(args, std::format("there is no HUD widget `{}`", *id));
    }
    return state;
}

Parsed<float> number(const CommandArgs& args, std::size_t index, std::string_view what) {
    const auto value = args.parse<float>(index, what);
    if (!value) {
        return std::unexpected(value.error());
    }
    if (!std::isfinite(*value)) {
        return failed(args, std::format("{} must be a finite number, got {}", what, engine_api::float_text(*value)));
    }
    return *value;
}

// `count` finite numbers starting at argument `first`.
Parsed<std::vector<float>> numbers(const CommandArgs& args, std::size_t first, std::size_t count,
                                   std::string_view what) {
    std::vector<float> values;
    for (std::size_t i = 0; i < count; ++i) {
        const auto value = number(args, first + i, what);
        if (!value) {
            return std::unexpected(value.error());
        }
        values.push_back(*value);
    }
    return values;
}

// `count` (3 or 4) color numbers from 0 to 1 starting at argument `first`.
Parsed<SrgbColor> color(const CommandArgs& args, std::size_t first, std::size_t count) {
    const auto values = numbers(args, first, count, "color");
    if (!values) {
        return std::unexpected(values.error());
    }
    for (const float value : *values) {
        if (value < 0.0F || value > 1.0F) {
            return failed(args, std::format("color numbers go from 0 to 1, got {}", engine_api::float_text(value)));
        }
    }
    return SrgbColor((*values)[0], (*values)[1], (*values)[2], count > 3 ? (*values)[3] : 1.0F);
}

bool same_color(const SrgbColor& a, const SrgbColor& b) {
    constexpr float tolerance = 1.0e-3F;
    return std::abs(a.r - b.r) < tolerance && std::abs(a.g - b.g) < tolerance && std::abs(a.b - b.b) < tolerance &&
           std::abs(a.a - b.a) < tolerance;
}

CommandResult set_text(World& world, const CommandArgs& args) {
    const auto id = args.parse<std::string>(0, "widget");
    if (!id) {
        return std::unexpected(id.error());
    }
    return done(args, world.resource<UiHud>().set_text(*id, joined(args, 1)));
}

template <bool visible>
CommandResult widget_visibility(World& world, const CommandArgs& args) {
    const auto values = words(args, 1);
    if (!values) {
        return std::unexpected(values.error());
    }
    return done(args, world.resource<UiHud>().set_visible((*values)[0], visible));
}

CommandResult assert_text(World& world, const CommandArgs& args) {
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    const std::string expected = joined(args, 1);
    if (!(*state)->visible || (*state)->text != expected) {
        return failed(args, std::format("widget `{}` is {} with `{}`, expected it shown with `{}`", (*state)->widget.id,
                                        shown_word((*state)->visible), (*state)->text, expected));
    }
    return CommandOutcome::proceed();
}

// Changes a widget's style; `count` color numbers follow the widget (3: the text, 4: the panel, 0: no panel).
CommandResult change_style(World& world, const CommandArgs& args, std::size_t count) {
    if (const auto counted = args.expect_count(count + 1); !counted) {
        return std::unexpected(counted.error());
    }
    std::optional<SrgbColor> wanted;
    if (count > 0) {
        const auto parsed = color(args, 1, count);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        wanted = *parsed;
    }
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    engine_api::HudStyle style = (*state)->style;
    if (count == 3) {
        style.color = wanted.value_or(SrgbColor::white());
    } else {
        style.panel = wanted;
    }
    const std::string id = (*state)->widget.id;
    return done(args, world.resource<UiHud>().set_style(id, style));
}

CommandResult set_text_color(World& world, const CommandArgs& args) {
    return change_style(world, args, 3);
}

CommandResult set_panel(World& world, const CommandArgs& args) {
    return change_style(world, args, 4);
}

CommandResult clear_panel(World& world, const CommandArgs& args) {
    return change_style(world, args, 0);
}

CommandResult assert_text_color(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(4); !counted) {
        return std::unexpected(counted.error());
    }
    const auto expected = color(args, 1, 3);
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    if (!same_color((*state)->style.color, *expected)) {
        return failed(args,
                      std::format("widget `{}` has color {}", (*state)->widget.id, css_color((*state)->style.color)));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_panel(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(5); !counted) {
        return std::unexpected(counted.error());
    }
    const auto expected = color(args, 1, 4);
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    const auto& panel = (*state)->style.panel;
    if (!panel || !same_color(*panel, *expected)) {
        return failed(args, std::format("widget `{}` has panel {}", (*state)->widget.id,
                                        panel ? css_color(*panel) : std::string("None")));
    }
    return CommandOutcome::proceed();
}

CommandResult set_fill(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(2); !counted) {
        return std::unexpected(counted.error());
    }
    const auto id = args.parse<std::string>(0, "widget");
    if (!id) {
        return std::unexpected(id.error());
    }
    const auto fill = number(args, 1, "fill");
    if (!fill) {
        return std::unexpected(fill.error());
    }
    return done(args, world.resource<UiHud>().set_fill(*id, *fill));
}

CommandResult change_map(World& world, const CommandArgs& args, engine_api::HudMap map) {
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    const std::string id = (*state)->widget.id;
    return done(args, world.resource<UiHud>().set_map(id, std::move(map)));
}

CommandResult map_rect(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(8); !counted) {
        return std::unexpected(counted.error());
    }
    const auto at = numbers(args, 1, 4, "corner");
    if (!at) {
        return std::unexpected(at.error());
    }
    const auto tint = color(args, 5, 3);
    if (!tint) {
        return std::unexpected(tint.error());
    }
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    engine_api::HudMap map = (*state)->map;
    map.rects.push_back({.min = UiVec2{(*at)[0], (*at)[1]}, .max = UiVec2{(*at)[2], (*at)[3]}, .color = *tint});
    return change_map(world, args, std::move(map));
}

CommandResult map_marker(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(7); !counted) {
        return std::unexpected(counted.error());
    }
    const auto at = numbers(args, 1, 3, "marker");
    if (!at) {
        return std::unexpected(at.error());
    }
    const auto tint = color(args, 4, 3);
    if (!tint) {
        return std::unexpected(tint.error());
    }
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    engine_api::HudMap map = (*state)->map;
    map.markers.push_back({.at = UiVec2{(*at)[0], (*at)[1]}, .size = (*at)[2], .color = *tint});
    return change_map(world, args, std::move(map));
}

CommandResult clear_map(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(1); !counted) {
        return std::unexpected(counted.error());
    }
    return change_map(world, args, {});
}

CommandResult assert_bar(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(2); !counted) {
        return std::unexpected(counted.error());
    }
    const auto expected = number(args, 1, "fill");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    if (!(*state)->visible || std::abs((*state)->fill - *expected) > 0.01F) {
        return failed(args, std::format("bar `{}` is {} with fill {:.3f} (text `{}`), expected it shown with {:.3f}",
                                        (*state)->widget.id, shown_word((*state)->visible), (*state)->fill,
                                        (*state)->text, *expected));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_map_markers(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(2); !counted) {
        return std::unexpected(counted.error());
    }
    const auto expected = args.parse<std::uint32_t>(1, "count");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    const std::size_t count = (*state)->map.markers.size();
    if (!(*state)->visible || count != *expected) {
        return failed(args, std::format("map `{}` is {} with {} markers, expected it shown with {}",
                                        (*state)->widget.id, shown_word((*state)->visible), count, *expected));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_map_marker(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(4); !counted) {
        return std::unexpected(counted.error());
    }
    const auto index = args.parse<std::uint32_t>(1, "index");
    if (!index) {
        return std::unexpected(index.error());
    }
    const auto at = numbers(args, 2, 2, "position");
    if (!at) {
        return std::unexpected(at.error());
    }
    const auto state = widget(world, args);
    if (!state) {
        return std::unexpected(state.error());
    }
    const auto& markers = (*state)->map.markers;
    if (*index >= markers.size()) {
        return failed(args, std::format("map `{}` has {} markers, there is no marker {}", (*state)->widget.id,
                                        markers.size(), *index));
    }
    const UiVec2 found = markers[*index].at;
    if (std::hypot(found.x - (*at)[0], found.y - (*at)[1]) > map_marker_tolerance) {
        return failed(args, std::format("marker {} of map `{}` is at ({:.3f}, {:.3f}), expected ({:.3f}, {:.3f})",
                                        *index, (*state)->widget.id, found.x, found.y, (*at)[0], (*at)[1]));
    }
    return CommandOutcome::proceed();
}

// ---- theme and view ----

// Whether the current theme is on screen; an error when its files failed. An app that draws nothing needs none.
std::expected<bool, std::string> theme_ready(World& world) {
    const auto& state = world.resource<const UiState>();
    const auto& theme = world.resource<const engine_api::UiTheme>();
    if (state.runtime == nullptr || state.applied == theme) {
        return true;
    }
    if (state.refused == theme) {
        return std::unexpected(state.theme_error);
    }
    return false;
}

CommandResult assert_fonts_loaded(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(0); !counted) {
        return std::unexpected(counted.error());
    }
    const auto ready = theme_ready(world);
    if (!ready) {
        return failed(args, ready.error());
    }
    if (!*ready) {
        return failed(args, "the UI theme's fonts or art are still loading");
    }
    return CommandOutcome::proceed();
}

CommandResult wait_theme_loaded(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(0); !counted) {
        return std::unexpected(counted.error());
    }
    const auto ready = theme_ready(world);
    if (!ready) {
        return failed(args, ready.error());
    }
    if (!*ready) {
        world.resource<engine_core::PendingCommandWork>().start();
        ++world.resource<UiState>().theme_waits;
    }
    return CommandOutcome::proceed();
}

// `assert.ui_viewport <width> <height>`: the size the UI lays out in (a browser canvas follows its window).
CommandResult assert_viewport(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(2); !counted) {
        return std::unexpected(counted.error());
    }
    const auto width = args.parse<std::uint32_t>(0, "width");
    if (!width) {
        return std::unexpected(width.error());
    }
    const auto height = args.parse<std::uint32_t>(1, "height");
    if (!height) {
        return std::unexpected(height.error());
    }
    const auto& state = world.resource<const UiState>();
    if (state.width != *width || state.height != *height) {
        return failed(args,
                      std::format("the view is {}x{}, expected {}x{}", state.width, state.height, *width, *height));
    }
    return CommandOutcome::proceed();
}

struct Command {
    std::string_view id;
    std::string_view usage;
    engine_api::CommandHandler handler;
};

}  // namespace

void register_ui_commands(engine_api::App& app) {
    const auto commands = std::to_array<Command>({
        {.id = "ui.show_panel", .usage = "ui.show_panel <panel>", .handler = &panel_visibility<true>},
        {.id = "ui.hide_panel", .usage = "ui.hide_panel <panel>", .handler = &panel_visibility<false>},
        {.id = "ui.hide_entry", .usage = "ui.hide_entry <panel> <entry>", .handler = &hide_entry},
        {.id = "ui.show_entry", .usage = "ui.show_entry <panel> <entry>", .handler = &show_entry},
        {.id = "ui.press", .usage = "ui.press <panel> <entry>", .handler = &press},
        {.id = "ui.list", .usage = "ui.list", .handler = &list},
        {.id = "ui.toggle_debug", .usage = "ui.toggle_debug", .handler = &toggle_debug},
        {.id = "assert.ui_debug", .usage = "assert.ui_debug <shown|hidden>", .handler = &assert_debug},
        {.id = "assert.ui_panel_state",
         .usage = "assert.ui_panel_state <panel> <shown|hidden>",
         .handler = &assert_panel_state},
        {.id = "ui.set_text", .usage = "ui.set_text <widget> <text...>", .handler = &set_text},
        {.id = "ui.show_widget", .usage = "ui.show_widget <widget>", .handler = &widget_visibility<true>},
        {.id = "ui.hide_widget", .usage = "ui.hide_widget <widget>", .handler = &widget_visibility<false>},
        {.id = "assert.ui_text", .usage = "assert.ui_text <widget> <text...>", .handler = &assert_text},
        {.id = "ui.set_text_color", .usage = "ui.set_text_color <widget> <r> <g> <b>", .handler = &set_text_color},
        {.id = "ui.set_panel", .usage = "ui.set_panel <widget> <r> <g> <b> <a>", .handler = &set_panel},
        {.id = "ui.clear_panel", .usage = "ui.clear_panel <widget>", .handler = &clear_panel},
        {.id = "assert.ui_text_color",
         .usage = "assert.ui_text_color <widget> <r> <g> <b>",
         .handler = &assert_text_color},
        {.id = "assert.ui_panel", .usage = "assert.ui_panel <widget> <r> <g> <b> <a>", .handler = &assert_panel},
        {.id = "ui.set_fill", .usage = "ui.set_fill <widget> <fill 0..1>", .handler = &set_fill},
        {.id = "ui.map_rect", .usage = "ui.map_rect <widget> <x0> <y0> <x1> <y1> <r> <g> <b>", .handler = &map_rect},
        {.id = "ui.map_marker", .usage = "ui.map_marker <widget> <x> <y> <size> <r> <g> <b>", .handler = &map_marker},
        {.id = "ui.clear_map", .usage = "ui.clear_map <widget>", .handler = &clear_map},
        {.id = "assert.ui_bar", .usage = "assert.ui_bar <widget> <fill 0..1>", .handler = &assert_bar},
        {.id = "assert.ui_map_markers",
         .usage = "assert.ui_map_markers <widget> <count>",
         .handler = &assert_map_markers},
        {.id = "assert.ui_map_marker",
         .usage = "assert.ui_map_marker <widget> <index> <x> <y>",
         .handler = &assert_map_marker},
        {.id = "assert.ui_fonts_loaded", .usage = "assert.ui_fonts_loaded", .handler = &assert_fonts_loaded},
        {.id = "ui.wait_theme_loaded", .usage = "ui.wait_theme_loaded", .handler = &wait_theme_loaded},
        {.id = "assert.ui_viewport", .usage = "assert.ui_viewport <width> <height>", .handler = &assert_viewport},
    });
    for (const Command& command : commands) {
        engine_api::register_command(app, command.id, command.usage, command.handler);
    }
}

}  // namespace retreat::engine_ui
