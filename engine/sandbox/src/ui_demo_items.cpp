// Ports of sandbox/src/item_grids.rs and greeting.rs: three grid windows (`sandbox.grids_show`: a 6x4 bag, two
// equipment slots, a 6x12 chest showing 4 rows) whose drop command `sandbox.grid_put <window>` moves an item when it
// fits, and a hidden panel `greeting` with a name field whose submit runs `sandbox.greet <name>`.
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <vector>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/ui_grid.hpp"
#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "ui_demo.hpp"

namespace sandbox {
namespace {

namespace api = retreat::engine_api;
using api::SrgbColor;
using api::UiCell;

constexpr const char* bag = "demo_bag";
constexpr const char* gear = "demo_gear";
constexpr const char* chest = "demo_chest";
constexpr std::array<const char*, 3> windows{bag, gear, chest};

struct DemoItem {
    std::string id;
    std::string grid;
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    UiCell size{1, 1};
    bool rotated = false;
    SrgbColor color{};
    std::optional<std::string> image{};
};

struct DemoGrids {
    bool shown = false;
    bool changed = false;
    std::vector<DemoItem> items{
        {.id = "sword", .grid = bag, .size = {1, 3}, .color = {0.45F, 0.30F, 0.20F}, .image = "textures/checker.png"},
        {.id = "shield", .grid = bag, .x = 2, .size = {2, 2}, .color = {0.20F, 0.35F, 0.55F}},
        {.id = "potion", .grid = bag, .x = 5, .y = 3, .color = {0.60F, 0.15F, 0.20F}},
        {.id = "helm", .grid = gear, .size = {2, 2}, .color = {0.50F, 0.50F, 0.55F}},
        {.id = "gem", .grid = chest, .y = 9, .color = {0.30F, 0.65F, 0.40F}},
    };
};

api::UiGridView view_of(const DemoGrids& demo, const std::string& grid) {
    api::UiGridView view;
    if (grid == bag) {
        view = {.title = "Bag", .columns = 6, .rows = 4, .order = 1, .footer = "Gold: 120"};
    } else if (grid == gear) {
        view = {.title = "Equipment",
                .columns = 4,
                .rows = 5,
                .slots = std::vector<api::UiGridSlot>{{.label = "Head", .x = 1, .y = 0, .size = {2, 2}},
                                                      {.label = "Hand", .x = 1, .y = 2, .size = {2, 3}}},
                .order = 0};
    } else {
        view = {.title = "Chest", .columns = 6, .rows = 12, .visible_rows = 4, .order = 2};
    }
    view.drop_command = "sandbox.grid_put " + grid;
    for (const DemoItem& item : demo.items) {
        if (item.grid != grid) {
            continue;
        }
        view.items.push_back(
            {.id = item.id,
             .x = item.x,
             .y = item.y,
             .size = item.size,
             .rotated = item.rotated,
             .color = item.color,
             .image = item.image,
             .label = item.id,
             .tooltip = {{.text = item.id, .color = {1.0F, 0.85F, 0.3F}},
                         {.text = std::format("{}x{} cells", item.size.x, item.size.y), .color = SrgbColor::white()}}});
    }
    return view;
}

// Writes the windows whenever the demo changed.
void show_demo_grids(api::World& world) {
    auto& demo = world.resource<DemoGrids>();
    if (!demo.changed) {
        return;
    }
    demo.changed = false;
    auto& grids = world.resource<api::UiGrids>();
    for (const char* grid : windows) {
        if (demo.shown) {
            grids.set_view(grid, view_of(demo, grid));
        } else if (grids.view(grid) != nullptr) {
            grids.remove_view(grid);
        }
    }
}

api::CommandResult set_shown(api::World& world, const api::CommandArgs& args, bool shown) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    auto& demo = world.resource<DemoGrids>();
    demo.shown = shown;
    demo.changed = true;
    return api::CommandOutcome::proceed();
}

api::CommandResult show_command(api::World& world, const api::CommandArgs& args) {
    return set_shown(world, args, true);
}

api::CommandResult hide_command(api::World& world, const api::CommandArgs& args) {
    return set_shown(world, args, false);
}

// `sandbox.grid_put <window> <item> <x> <y> <0|1>`: the drop of every demo window.
api::CommandResult put_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(5); !count) {
        return std::unexpected(count.error());
    }
    const std::string grid = args.rest(0)[0];
    const std::string id = args.rest(0)[1];
    const auto x = args.parse<std::uint32_t>(2, "x");
    if (!x) {
        return std::unexpected(x.error());
    }
    const auto y = args.parse<std::uint32_t>(3, "y");
    if (!y) {
        return std::unexpected(y.error());
    }
    const auto turned = args.parse<std::uint32_t>(4, "rotated");
    if (!turned) {
        return std::unexpected(turned.error());
    }
    if (std::ranges::find(windows, grid) == windows.end()) {
        return std::unexpected(args.failure(std::format("`{}` is not a demo window", grid)));
    }
    auto& demo = world.resource<DemoGrids>();
    const auto item = std::ranges::find(demo.items, id, &DemoItem::id);
    if (item == demo.items.end()) {
        return std::unexpected(args.failure(std::format("no demo item `{}`", id)));
    }
    const bool rotated = *turned == 1;
    const UiCell size = rotated ? UiCell{item->size.y, item->size.x} : item->size;
    if (!api::fits_at(view_of(demo, grid), id, size, *x, *y)) {
        return std::unexpected(args.failure(std::format("`{}` does not fit at ({}, {}) of {}", id, *x, *y, grid)));
    }
    item->grid = grid;
    item->x = *x;
    item->y = *y;
    item->rotated = rotated && grid != gear;  // a slot shows its item upright
    demo.changed = true;
    return api::CommandOutcome::proceed();
}

api::CommandResult greet_command(api::World& world, const api::CommandArgs& args) {
    std::string name;
    for (const std::string& word : args.rest(0)) {
        name += (name.empty() ? "" : " ") + word;
    }
    if (name.empty()) {
        return std::unexpected(args.failure("give a name to greet"));
    }
    if (const auto set = world.resource<api::UiHud>().set_text("greeting_text", std::format("Hello, {}!", name));
        !set) {
        return std::unexpected(args.failure(set.error()));
    }
    return api::CommandOutcome::proceed();
}

}  // namespace

void install_ui_demo_items(api::App& app) {
    api::add_ui_grid_contract(app);
    app.insert_resource(DemoGrids{});
    api::register_command(app, "sandbox.grids_show", "sandbox.grids_show", &show_command);
    api::register_command(app, "sandbox.grids_hide", "sandbox.grids_hide", &hide_command);
    api::register_command(app, "sandbox.grid_put", "sandbox.grid_put <window> <item> <x> <y> <0|1>", &put_command);
    app.add_system(api::Schedule::Update, api::system_desc("sandbox.show_demo_grids", &show_demo_grids, {},
                                                           {std::string(api::write_grid_views_set)}));

    api::register_panel(
        app, {.id = "greeting",
              .title = "Greeting",
              .anchor = api::PanelAnchor::TopRight,
              .direction = api::PanelDirection::Column,
              .entries = {{.id = "greet", .label = "Greet", .command_line = "ui.submit_field greeting name"}},
              .visible = false});
    api::register_text_fields(app, "greeting",
                              {{.id = "name",
                                .placeholder = "Your name",
                                .max_chars = 12,
                                .submit_command = "sandbox.greet",
                                .empty_submit_line = std::nullopt}});
    api::register_hud_widget(app, {.id = "greeting_text",
                                   .anchor = api::HudAnchor::BottomCenter,
                                   .kind = api::HudKind::text(28.0F),
                                   .visible = true});
    api::register_command(app, "sandbox.greet", "sandbox.greet <name...>", &greet_command);
}

}  // namespace sandbox
