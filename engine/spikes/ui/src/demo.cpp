// The demo state every check of the spike starts from.
#include "app.hpp"

namespace retreat_spike_ui {

UiModel demo_model(Vec2 viewport) {
    UiModel model;
    model.viewport = viewport;
    model.key_names = {{"extract", "E"}, {"inventory", "I"}, {"pause", "Escape"}};
    Panel actions;
    actions.id = "actions";
    actions.title = "Actions";
    actions.entries = {
        {.id = "inventory", .label = "Inventory [{key:inventory}]", .command_line = "game.use inventory"},
        {.id = "extract", .label = "Extract [{key:extract}]", .command_line = "game.use extract"}};
    Panel login;
    login.id = "login";
    login.title = "Account";
    login.fields = {{.id = "name", .placeholder = "Your name", .max_chars = 24, .submit_command = "game.say"}};
    login.entries = {{.id = "enter", .label = "Log in", .command_line = "ui.submit_field login name"}};
    Panel debug;
    debug.id = "tools";
    debug.anchor = PanelAnchor::TopRight;
    debug.direction = PanelDirection::Row;
    debug.entries = {{.id = "menu", .label = "Menu [{key:pause}]", .command_line = "ui.show_panel pause"},
                     {.id = "help", .label = "Help", .command_line = "game.use help"}};
    Panel pause;
    pause.id = "pause";
    pause.title = "Paused";
    pause.anchor = PanelAnchor::Center;
    pause.visible = false;
    pause.entries = {{.id = "resume", .label = "Resume", .command_line = "ui.hide_panel pause"},
                     {.id = "settings", .label = "Settings", .command_line = "game.use settings"},
                     {.id = "quit", .label = "Quit [{key:pause}]", .command_line = "game.use quit"}};
    model.panels = {actions, login, debug, pause};

    GridView bag;
    bag.id = "bag";
    bag.title = "Backpack";
    bag.columns = 6;
    bag.rows = 5;
    bag.drop_command = "grid.move bag";
    bag.items = {{.id = "sword",
                  .x = 0,
                  .y = 0,
                  .width = 1,
                  .height = 3,
                  .label = "Sword",
                  .color = "#c8b060",
                  .tooltip = {"Rusty Sword", "Damage 4-7", "Weight 3"}},
                 {.id = "potion",
                  .x = 2,
                  .y = 0,
                  .width = 1,
                  .height = 1,
                  .label = "x3",
                  .color = "#c8483c",
                  .tooltip = {"Health Potion", "Restores 30"}},
                 {.id = "shield", .x = 3, .y = 1, .width = 2, .height = 2, .label = "Shield", .color = "#4a80d6"}};
    GridView chest;
    chest.id = "chest";
    chest.title = "Town Chest";
    chest.columns = 6;
    chest.rows = 5;
    chest.order = 1;
    chest.drop_command = "grid.move chest";
    chest.items = {{.id = "bow", .x = 1, .y = 1, .width = 2, .height = 3, .label = "Bow", .color = "#5fa05f"},
                   {.id = "ring", .x = 4, .y = 0, .width = 1, .height = 1, .label = "Ring", .color = "#a05fc8"}};
    model.grids = {bag, chest};

    model.hud.lines = {"Crystal Mines, depth 2", "Gold 1240   Keys 1"};
    model.hud.bars = {{.id = "health", .fraction = 0.72F, .text = "86 / 120"},
                      {.id = "stamina", .fraction = 0.45F, .text = "45 / 100"},
                      {.id = "mana", .fraction = 0.9F, .text = "54 / 60"}};
    return model;
}

}  // namespace retreat_spike_ui
