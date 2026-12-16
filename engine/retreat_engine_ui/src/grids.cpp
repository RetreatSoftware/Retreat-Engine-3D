// Item grid windows: the mouse and keys (hover, wheel scroll, press to drag, R or the right button to rotate,
// release to drop, Escape to cancel, Shift-press to move across) and the `ui.*` grid commands (port of
// ui_grids.rs). Mouse and commands change the same UiGrids state, and a drop either way is queued and runs the
// view's command line here, never inside another command. The pointer changes hover and target only when it moves,
// so a script's hover or target stays put under a still mouse. Touch is not handled.
#include <cmath>
#include <format>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "retreat_engine_api/analog_input.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/ui_grid.hpp"
#include "retreat_engine_core/command_dispatch.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_input/input.hpp"
#include "state.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::InputKey;
using engine_api::UiCell;
using engine_api::UiGridItem;
using engine_api::UiGrids;
using engine_api::UiGridView;
using engine_api::UiVec2;
using engine_api::World;

struct PointerHit {
    std::string grid;
    UiCell cell{};
    std::optional<std::pair<std::string, UiCell>> item;  // (id, grabbed cell of it)
};

std::optional<PointerHit> hit_at(const UiGrids& grids, const engine_api::GridLayout& layout, UiVec2 point) {
    for (const engine_api::GridWindowRect& window : layout.windows) {
        const UiGridView* view = grids.view(window.grid);
        const std::uint32_t scroll = grids.scroll(window.grid);
        const auto cell = view != nullptr ? engine_api::cell_at(window, layout.cell, scroll, point) : std::nullopt;
        if (!cell) {
            continue;
        }
        PointerHit hit{.grid = window.grid, .cell = *cell, .item = std::nullopt};
        if (const UiGridItem* item = engine_api::item_at(*view, window, layout.cell, scroll, point)) {
            UiCell grab{0, 0};
            if (view->is_cells()) {
                grab = {cell->x > item->x ? cell->x - item->x : 0, cell->y > item->y ? cell->y - item->y : 0};
            }
            hit.item = std::make_pair(item->id, grab);
        }
        return hit;
    }
    return std::nullopt;
}

// Queues the drop of the current drag at its target and ends the drag. Nothing runs when there is no target or the
// item would land exactly where it is.
void drop_dragged(UiGrids& grids, std::vector<std::string>& drops) {
    const auto drag = grids.cancel_drag();
    if (!drag || !drag->target) {
        return;
    }
    const auto& [grid, origin] = *drag->target;
    const UiGridView* view = grids.view(grid);
    if (view == nullptr) {
        return;
    }
    const UiGridItem* item = view->item(drag->item);
    const bool unchanged = grid == drag->grid && item != nullptr && item->x == origin.x && item->y == origin.y &&
                           item->rotated == drag->rotated;
    if (!unchanged) {
        drops.push_back(engine_api::drop_command_line(*view, drag->item, origin.x, origin.y, drag->rotated));
    }
}

// The drag's target, or the hovered item, follows the pointer at `hit`.
void follow_pointer(UiGrids& grids, const std::optional<PointerHit>& hit) {
    if (engine_api::UiGridDrag* drag = grids.drag_mut(); drag != nullptr) {
        drag->target.reset();
        if (const UiGridView* view = hit ? grids.view(hit->grid) : nullptr; view != nullptr && hit) {
            if (const auto origin = engine_api::drop_origin(*view, hit->cell, drag->grab, drag->drawn_size())) {
                drag->target = std::make_pair(hit->grid, *origin);
            }
        }
        grids.set_hovered(std::nullopt);
        return;
    }
    if (hit && hit->item) {
        grids.set_hovered(std::make_pair(hit->grid, hit->item->first));
    } else {
        grids.set_hovered(std::nullopt);
    }
}

void press(World& world, UiVec2 point) {
    auto& grids = world.resource<UiGrids>();
    const std::optional<PointerHit> hit = hit_at(grids, grid_layout(world), point);
    if (grids.drag() || !hit || !hit->item) {
        return;
    }
    const auto& keys = world.resource<const engine_input::InputState>();
    const bool shift = keys.down.contains(InputKey::ShiftLeft) || keys.right_shift_down;
    if (shift && !world.resource<const engine_input::InputGate>().typing) {
        // Shift-press moves the item to another window without a drag; with no room or no other window nothing
        // happens (as a drop that cannot land).
        if (auto line = grids.quick_move_line(hit->grid, hit->item->first)) {
            world.resource<UiState>().grid_drops.push_back(*std::move(line));
        }
        return;
    }
    if (grids.start_drag(hit->grid, hit->item->first, hit->item->second)) {
        follow_pointer(grids, hit);
    }
}

void scroll_under(World& world, UiVec2 point, float wheel) {
    auto& grids = world.resource<UiGrids>();
    for (const engine_api::GridWindowRect& window : grid_layout(world).windows) {
        if (!engine_api::rect_contains(window.rect, point)) {
            continue;
        }
        const auto rows = static_cast<std::int64_t>(std::lround(wheel));
        const std::int64_t row = std::max<std::int64_t>(std::int64_t{grids.scroll(window.grid)} - rows, 0);
        // The window is laid out, so it is shown: there is no error to report.
        [[maybe_unused]] const auto shown = grids.set_scroll(window.grid, static_cast<std::uint32_t>(row));
        return;
    }
}

void handle_pointer(World& world) {
    auto& grids = world.resource<UiGrids>();
    auto& state = world.resource<UiState>();
    const auto& input = world.resource<const engine_input::InputState>();
    const bool typing = world.resource<const engine_input::InputGate>().typing;
    const auto pressed = [&input](InputKey key) { return input.just_pressed.contains(key); };
    // Keys act on a drag whether it came from the mouse or a script.
    if (grids.drag()) {
        if (!typing && pressed(InputKey::Escape)) {
            static_cast<void>(grids.cancel_drag());
        } else if ((!typing && pressed(InputKey::R)) || pressed(InputKey::MouseRight)) {
            grids.drag_mut()->rotate();
        }
    }
    const bool usable = !grids.empty() && !state.hidden && !world.resource<const engine_api::CursorCapture>().captured;
    float scrolled = 0.0F;
    for (const engine_input::InputEvent& event : input.events) {
        if (const auto* move = std::get_if<engine_input::PointerMoveEvent>(&event)) {
            const UiVec2 point{move->x, move->y};
            const bool moved = !state.pointer || state.pointer->x != point.x || state.pointer->y != point.y;
            state.pointer = point;
            if (moved && usable) {
                follow_pointer(grids, hit_at(grids, grid_layout(world), point));
            }
        } else if (!usable || !state.pointer) {
            continue;
        } else if (const auto* wheel = std::get_if<engine_input::WheelEvent>(&event)) {
            scrolled += wheel->y;
        } else if (const auto* key = std::get_if<engine_input::KeyEvent>(&event)) {
            if (key->key != InputKey::MouseLeft || key->repeat) {
                continue;
            }
            if (key->down) {
                press(world, *state.pointer);
            } else if (grids.drag()) {
                drop_dragged(grids, state.grid_drops);
            }
        }
    }
    // Summed before rounding: a touchpad sends many small steps.
    if (scrolled != 0.0F && state.pointer) {
        scroll_under(world, *state.pointer, scrolled);
    }
    for (const std::string& line : std::exchange(state.grid_drops, {})) {
        engine_core::dispatch_command_line(world, "grid drop", line);
    }
}

// --- commands ------------------------------------------------------------------------------------------------

template <class T>
using Parsed = std::expected<T, CommandError>;

std::unexpected<CommandError> failed(const CommandArgs& args, std::string_view message) {
    return std::unexpected(args.failure(message));
}

// The first `N` words, of exactly `N`.
template <std::size_t N>
Parsed<std::array<std::string, N>> words(const CommandArgs& args) {
    if (const auto count = args.expect_count(N); !count) {
        return std::unexpected(count.error());
    }
    std::array<std::string, N> out;
    for (std::size_t i = 0; i < N; ++i) {
        out.at(i) = args.rest(0)[i];
    }
    return out;
}

Parsed<const UiGridView*> view_of(World& world, const CommandArgs& args, const std::string& grid) {
    const auto& grids = world.resource<const UiGrids>();
    if (const UiGridView* view = grids.view(grid)) {
        return view;
    }
    return failed(args, grids.unknown(grid));
}

Parsed<const UiGridItem*> item_of(World& world, const CommandArgs& args, const std::string& grid,
                                  const std::string& id) {
    const auto view = view_of(world, args, grid);
    if (!view) {
        return std::unexpected(view.error());
    }
    if (const UiGridItem* item = (*view)->item(id)) {
        return item;
    }
    return failed(args, std::format("window `{}` shows no item `{}`", grid, id));
}

CommandResult checked(const CommandArgs& args, const std::expected<void, std::string>& result) {
    if (!result) {
        return failed(args, result.error());
    }
    return CommandOutcome::proceed();
}

constexpr std::string_view no_drag = "nothing is being dragged; start with `ui.drag_start <grid> <item>`";

CommandResult list_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const auto& grids = world.resource<const UiGrids>();
    for (const engine_api::GridViewRef& ref : grids.views()) {
        std::string items;
        for (const UiGridItem& item : ref.view->items) {
            items += std::format("{}{} at ({}, {}){}", items.empty() ? "" : ", ", item.id, item.x, item.y,
                                 item.rotated ? " rotated" : "");
        }
        engine_core::log_info(
            world, std::format("ui grid `{}` `{}`: {}x{} cells, first row {}, items [{}]", ref.id, ref.view->title,
                               ref.view->columns, ref.view->rows, grids.scroll(ref.id), items));
    }
    return CommandOutcome::proceed();
}

CommandResult scroll_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto row = args.parse<std::uint32_t>(1, "first row");
    if (!row) {
        return std::unexpected(row.error());
    }
    return checked(args, world.resource<UiGrids>().set_scroll(args.rest(0)[0], *row));
}

CommandResult drag_start_command(World& world, const CommandArgs& args) {
    const auto names = words<2>(args);
    if (!names) {
        return std::unexpected(names.error());
    }
    return checked(args, world.resource<UiGrids>().start_drag((*names)[0], (*names)[1], {0, 0}));
}

CommandResult drag_first_command(World& world, const CommandArgs& args) {
    const auto names = words<1>(args);
    if (!names) {
        return std::unexpected(names.error());
    }
    const std::string& grid = (*names)[0];
    const auto view = view_of(world, args, grid);
    if (!view) {
        return std::unexpected(view.error());
    }
    // Reading order: a script cannot know a rolled drop's id.
    const UiGridItem* first = nullptr;
    for (const UiGridItem& item : (*view)->items) {
        if (first == nullptr || std::tie(item.y, item.x, item.id) < std::tie(first->y, first->x, first->id)) {
            first = &item;
        }
    }
    if (first == nullptr) {
        return failed(args, std::format("window `{}` has no items", grid));
    }
    const std::string id = first->id;
    return checked(args, world.resource<UiGrids>().start_drag(grid, id, {0, 0}));
}

CommandResult drag_rotate_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    engine_api::UiGridDrag* drag = world.resource<UiGrids>().drag_mut();
    if (drag == nullptr) {
        return failed(args, no_drag);
    }
    drag->rotate();
    return CommandOutcome::proceed();
}

// The dragged item would land with its top-left at (x, y) of `grid` (a slot window: slot x).
CommandResult aim(World& world, const CommandArgs& args) {
    const auto x = args.parse<std::uint32_t>(1, "x");
    if (!x) {
        return std::unexpected(x.error());
    }
    const auto y = args.parse<std::uint32_t>(2, "y");
    if (!y) {
        return std::unexpected(y.error());
    }
    const std::string grid = args.rest(0)[0];
    const auto view = view_of(world, args, grid);
    if (!view) {
        return std::unexpected(view.error());
    }
    engine_api::UiGridDrag* drag = world.resource<UiGrids>().drag_mut();
    if (drag == nullptr) {
        return failed(args, no_drag);
    }
    drag->target = std::make_pair(grid, UiCell{*x, *y});
    return CommandOutcome::proceed();
}

CommandResult drag_over_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    return aim(world, args);
}

CommandResult drag_drop_command(World& world, const CommandArgs& args) {
    if (args.rest(0).size() != 0 && args.rest(0).size() != 3) {
        return failed(args, "expected no arguments, or <grid> <x> <y>");
    }
    if (!world.resource<const UiGrids>().drag()) {
        return failed(args, no_drag);
    }
    if (!args.rest(0).empty()) {
        if (const auto aimed = aim(world, args); !aimed) {
            return aimed;
        }
    }
    auto& grids = world.resource<UiGrids>();
    if (const auto& drag = grids.drag(); !drag || !drag->target) {
        return failed(args, "the dragged item is over no window; use `ui.drag_over <grid> <x> <y>`");
    }
    drop_dragged(grids, world.resource<UiState>().grid_drops);
    return CommandOutcome::proceed();
}

CommandResult drag_cancel_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    if (!world.resource<UiGrids>().cancel_drag()) {
        return failed(args, no_drag);
    }
    return CommandOutcome::proceed();
}

CommandResult quick_move_command(World& world, const CommandArgs& args) {
    const auto names = words<2>(args);
    if (!names) {
        return std::unexpected(names.error());
    }
    auto line = world.resource<const UiGrids>().quick_move_line((*names)[0], (*names)[1]);
    if (!line) {
        return failed(args, line.error());
    }
    world.resource<UiState>().grid_drops.push_back(*std::move(line));
    return CommandOutcome::proceed();
}

CommandResult hover_command(World& world, const CommandArgs& args) {
    const auto names = words<2>(args);
    if (!names) {
        return std::unexpected(names.error());
    }
    if (const auto item = item_of(world, args, (*names)[0], (*names)[1]); !item) {
        return std::unexpected(item.error());
    }
    world.resource<UiGrids>().set_hovered(std::make_pair((*names)[0], (*names)[1]));
    return CommandOutcome::proceed();
}

CommandResult unhover_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    world.resource<UiGrids>().set_hovered(std::nullopt);
    return CommandOutcome::proceed();
}

CommandResult assert_item_command(World& world, const CommandArgs& args) {
    const std::size_t count = args.rest(0).size();
    if (count != 4 && count != 5) {
        return failed(args, "expected <grid> <item> <x> <y> [upright|rotated]");
    }
    const auto x = args.parse<std::uint32_t>(2, "x");
    if (!x) {
        return std::unexpected(x.error());
    }
    const auto y = args.parse<std::uint32_t>(3, "y");
    if (!y) {
        return std::unexpected(y.error());
    }
    std::optional<bool> rotated;
    if (count == 5) {
        const std::string word = args.rest(0)[4];
        if (word != "upright" && word != "rotated") {
            return failed(args, std::format("`{}` is not upright or rotated", word));
        }
        rotated = word == "rotated";
    }
    const std::string grid = args.rest(0)[0];
    const std::string id = args.rest(0)[1];
    const auto item = item_of(world, args, grid, id);
    if (!item) {
        return std::unexpected(item.error());
    }
    const UiGridItem& found = **item;
    if (found.x != *x || found.y != *y || (rotated && *rotated != found.rotated)) {
        const std::string_view wanted = !rotated ? "" : (*rotated ? " rotated" : " upright");
        return failed(args, std::format("item `{}` of `{}` is at ({}, {}) {}, expected ({}, {}){}", id, grid, found.x,
                                        found.y, found.rotated ? "rotated" : "upright", *x, *y, wanted));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_absent_command(World& world, const CommandArgs& args) {
    const auto names = words<2>(args);
    if (!names) {
        return std::unexpected(names.error());
    }
    const auto view = view_of(world, args, (*names)[0]);
    if (!view) {
        return std::unexpected(view.error());
    }
    if (const UiGridItem* item = (*view)->item((*names)[1])) {
        return failed(args,
                      std::format("window `{}` shows item `{}` at ({}, {})", (*names)[0], item->id, item->x, item->y));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_count_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::uint32_t>(1, "items");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const std::string grid = args.rest(0)[0];
    const auto view = view_of(world, args, grid);
    if (!view) {
        return std::unexpected(view.error());
    }
    if ((*view)->items.size() != *expected) {
        return failed(args,
                      std::format("window `{}` shows {} items, expected {}", grid, (*view)->items.size(), *expected));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_shown_command(World& world, const CommandArgs& args) {
    const auto names = words<1>(args);
    if (!names) {
        return std::unexpected(names.error());
    }
    if (const auto view = view_of(world, args, (*names)[0]); !view) {
        return std::unexpected(view.error());
    }
    return CommandOutcome::proceed();
}

CommandResult assert_hidden_command(World& world, const CommandArgs& args) {
    const auto names = words<1>(args);
    if (!names) {
        return std::unexpected(names.error());
    }
    if (world.resource<const UiGrids>().view((*names)[0]) != nullptr) {
        return failed(args, std::format("grid window `{}` is shown", (*names)[0]));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_scroll_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::uint32_t>(1, "row");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const std::string grid = args.rest(0)[0];
    if (const auto view = view_of(world, args, grid); !view) {
        return std::unexpected(view.error());
    }
    const std::uint32_t actual = world.resource<const UiGrids>().scroll(grid);
    if (actual != *expected) {
        return failed(args, std::format("window `{}` shows row {} first, expected {}", grid, actual, *expected));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_tooltip_command(World& world, const CommandArgs& args) {
    std::string expected;
    for (const std::string& word : args.rest(0)) {
        expected += (expected.empty() ? "" : " ") + word;
    }
    if (expected.empty()) {
        return failed(args, "expected the text of a tooltip line");
    }
    const auto& grids = world.resource<const UiGrids>();
    if (!grids.hovered()) {
        return failed(args, "no item is hovered; use `ui.hover_item <grid> <item>`");
    }
    const auto& [grid, id] = *grids.hovered();
    const UiGridView* view = grids.view(grid);
    const UiGridItem* item = view != nullptr ? view->item(id) : nullptr;
    std::string lines;
    if (item != nullptr) {
        for (const engine_api::UiTooltipLine& line : item->tooltip) {
            if (line.text == expected) {
                return CommandOutcome::proceed();
            }
            lines += std::format("{}\"{}\"", lines.empty() ? "" : ", ", line.text);
        }
    }
    return failed(args, std::format("the tooltip of `{}` has lines [{}], none is `{}`", id, lines, expected));
}

CommandResult assert_dragging_command(World& world, const CommandArgs& args) {
    const auto names = words<1>(args);
    if (!names) {
        return std::unexpected(names.error());
    }
    const auto& drag = world.resource<const UiGrids>().drag();
    const std::string actual = drag ? drag->item : "nothing";
    if (actual != (*names)[0]) {
        return failed(args, std::format("dragging {}, expected {}", actual, (*names)[0]));
    }
    return CommandOutcome::proceed();
}

}  // namespace

void install_grid_commands(engine_api::App& app) {
    using engine_api::register_command;
    register_command(app, "ui.list_grids", "ui.list_grids", &list_command);
    register_command(app, "ui.scroll_grid", "ui.scroll_grid <grid> <first row>", &scroll_command);
    register_command(app, "ui.drag_start", "ui.drag_start <grid> <item>", &drag_start_command);
    register_command(app, "ui.drag_first", "ui.drag_first <grid>", &drag_first_command);
    register_command(app, "ui.drag_rotate", "ui.drag_rotate", &drag_rotate_command);
    register_command(app, "ui.drag_over", "ui.drag_over <grid> <x> <y>", &drag_over_command);
    register_command(app, "ui.drag_drop", "ui.drag_drop [<grid> <x> <y>]", &drag_drop_command);
    register_command(app, "ui.drag_cancel", "ui.drag_cancel", &drag_cancel_command);
    register_command(app, "ui.quick_move", "ui.quick_move <grid> <item>", &quick_move_command);
    register_command(app, "ui.hover_item", "ui.hover_item <grid> <item>", &hover_command);
    register_command(app, "ui.unhover", "ui.unhover", &unhover_command);
    register_command(app, "assert.ui_grid_item", "assert.ui_grid_item <grid> <item> <x> <y> [upright|rotated]",
                     &assert_item_command);
    register_command(app, "assert.ui_grid_absent", "assert.ui_grid_absent <grid> <item>", &assert_absent_command);
    register_command(app, "assert.ui_grid_count", "assert.ui_grid_count <grid> <items>", &assert_count_command);
    register_command(app, "assert.ui_grid_shown", "assert.ui_grid_shown <grid>", &assert_shown_command);
    register_command(app, "assert.ui_grid_hidden", "assert.ui_grid_hidden <grid>", &assert_hidden_command);
    register_command(app, "assert.ui_grid_scroll", "assert.ui_grid_scroll <grid> <row>", &assert_scroll_command);
    register_command(app, "assert.ui_tooltip", "assert.ui_tooltip <text...>", &assert_tooltip_command);
    register_command(app, "assert.ui_dragging", "assert.ui_dragging <item|nothing>", &assert_dragging_command);
    app.add_system(engine_api::Schedule::Update, engine_api::system_desc("ui.grid_pointer", &handle_pointer,
                                                                         {std::string(engine_api::read_grid_views_set)},
                                                                         {"input.release_tapped_paused"}));
}

}  // namespace retreat::engine_ui
