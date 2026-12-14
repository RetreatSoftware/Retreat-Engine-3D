// The UI commands that need the drawn side or the layout: `ui.hide_all`, `input.pointer_move_to <element>`,
// `assert.ui_grid_lines` and `assert.ui_images_loaded` (ui_hide_all.rs, pointer_input.rs, ui_grids.rs).
#include <cmath>
#include <format>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/ui_grid.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_input/input.hpp"
#include "state.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::UiRect;
using engine_api::World;

std::unexpected<CommandError> failed(const CommandArgs& args, std::string_view message) {
    return std::unexpected(args.failure(message));
}

CommandResult hide_all_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const std::string word = args.rest(0)[0];
    if (word != "on" && word != "off") {
        return failed(args, std::format("expected `on` or `off`, got `{}`", word));
    }
    world.resource<UiState>().hidden = word == "on";
    return CommandOutcome::proceed();
}

// Where a UI element is now: `ui/<panel>`, `ui/<panel>/<button or field>`, `ui/grid/<id>` or `ui/grid/<id>/cells`. An
// empty rect: the element exists but is not laid out. nullopt: no such element.
std::optional<UiRect> element_rect(World& world, std::string_view name) {
    constexpr std::string_view prefix = "ui/";
    if (!name.starts_with(prefix)) {
        return std::nullopt;
    }
    const std::string_view rest = name.substr(prefix.size());
    const std::size_t slash = rest.find('/');
    if (slash == std::string_view::npos) {
        // A panel's own box.
        const auto& all = world.resource<const engine_api::UiPanels>();
        if (all.panel(rest) == nullptr) {
            return std::nullopt;
        }
        const auto& size = world.resource<const UiState>();
        for (const auto& [panel, layout] :
             all.layouts({static_cast<float>(size.width), static_cast<float>(size.height)})) {
            if (panel == rest && !size.hidden) {
                return layout.bounds;
            }
        }
        return UiRect{};
    }
    const std::string_view first = rest.substr(0, slash);
    std::string_view second = rest.substr(slash + 1);
    const auto& state = world.resource<const UiState>();
    if (first == "grid") {
        const bool cells = second.ends_with("/cells");
        if (cells) {
            second.remove_suffix(std::string_view("/cells").size());
        }
        if (world.resource<const engine_api::UiGrids>().view(second) == nullptr) {
            return std::nullopt;
        }
        const engine_api::GridLayout layout = grid_layout(world);
        const engine_api::GridWindowRect* window = layout.window(second);
        if (window == nullptr || state.hidden) {
            return UiRect{};
        }
        return cells ? window->cells : window->rect;
    }
    const auto& panels = world.resource<const engine_api::UiPanels>();
    const bool declared = panels.entry(first, second).has_value() || panels.text_field(first, second).has_value();
    if (!declared) {
        return std::nullopt;
    }
    const engine_api::UiVec2 viewport{static_cast<float>(state.width), static_cast<float>(state.height)};
    for (const auto& [panel, layout] : panels.layouts(viewport)) {
        if (panel != first || state.hidden) {
            continue;
        }
        for (const auto* slots : {&layout.buttons, &layout.fields}) {
            for (const engine_api::UiSlot& slot : *slots) {
                if (slot.id == second) {
                    return slot.rect;
                }
            }
        }
    }
    return UiRect{};
}

CommandResult pointer_move_to_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const std::string name = args.rest(0)[0];
    const auto rect = element_rect(world, name);
    if (!rect) {
        return failed(args, std::format("`{}` is not a UI node", name));
    }
    if (rect->width <= 0.0F || rect->height <= 0.0F) {
        return failed(args, std::format("UI node `{}` has no size yet (not laid out, or hidden)", name));
    }
    if (!world.resource<const engine_input::PointerFacts>().has_window) {
        return failed(args,
                      "there is no primary window, so a real pointer or key cannot reach the game; run the script in "
                      "a window (without --headless)");
    }
    engine_input::queue_script_pointer(world, rect->left + rect->width / 2.0F, rect->top + rect->height / 2.0F);
    return CommandOutcome::proceed();
}

// Whether lines drawn in `line` between cells of `cell` show the same over any scene.
bool grid_lines_always_show(const engine_api::SrgbColor& line, const engine_api::SrgbColor& cell) {
    const auto brightness = [](const engine_api::SrgbColor& c) { return (c.r + c.g + c.b) / 3.0F; };
    return line.a >= 1.0F && cell.a >= 1.0F && std::abs(brightness(line) - brightness(cell)) >= 0.1F;
}

CommandResult assert_grid_lines_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const std::string grid = args.rest(0)[0];
    const auto& grids = world.resource<const engine_api::UiGrids>();
    const engine_api::UiGridView* view = grids.view(grid);
    if (view == nullptr) {
        return failed(args, grids.unknown(grid));
    }
    if (!view->is_cells()) {
        return failed(args, std::format("`{}` has slots, not cells: it draws no lines", grid));
    }
    if (world.resource<const UiState>().runtime == nullptr) {
        return failed(args, std::format("`{}` is not drawn: this app draws nothing (--no-render)", grid));
    }
    const auto& look = world.resource<const engine_api::UiTheme>().grid;
    if (!grid_lines_always_show(look.line, look.cell)) {
        return failed(args, std::format("the lines of `{}` are {} on cells {}: not opaque or too close to the cells, "
                                        "so they vanish over some scenes",
                                        grid, css_color(look.line), css_color(look.cell)));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_images_loaded_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const auto& state = world.resource<const UiState>();
    if (state.runtime == nullptr) {
        return CommandOutcome::proceed();
    }
    std::string waiting;
    for (const engine_api::GridViewRef& ref : world.resource<const engine_api::UiGrids>().views()) {
        for (const engine_api::UiGridItem& item : ref.view->items) {
            if (!item.image || state.icons.contains(*item.image)) {
                continue;
            }
            if (const auto error = state.icon_errors.find(*item.image); error != state.icon_errors.end()) {
                return failed(args, std::format("icon `{}` failed to load: {}", error->first, error->second));
            }
            waiting += std::format("{}\"{}\"", waiting.empty() ? "" : ", ", *item.image);
        }
    }
    if (!waiting.empty()) {
        return failed(args, std::format("icons still loading: [{}]", waiting));
    }
    return CommandOutcome::proceed();
}

}  // namespace

void install_extra_commands(engine_api::App& app) {
    using engine_api::register_command;
    register_command(app, "ui.hide_all", "ui.hide_all <on|off>", &hide_all_command);
    register_command(app, "input.pointer_move_to", "input.pointer_move_to <element>", &pointer_move_to_command);
    register_command(app, "assert.ui_grid_lines", "assert.ui_grid_lines <grid>", &assert_grid_lines_command);
    register_command(app, "assert.ui_images_loaded", "assert.ui_images_loaded", &assert_images_loaded_command);
}

}  // namespace retreat::engine_ui
