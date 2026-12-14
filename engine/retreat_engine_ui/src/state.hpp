// What the UI's commands and systems share (a resource).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "files.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/ui_grid.hpp"
#include "retreat_engine_api/ui_theme.hpp"
#include "runtime.hpp"

namespace retreat::engine_ui {

struct UiState {  // NOLINT(bugprone-exception-escape): MSVC's map move constructor allocates
    // Null in an app that draws nothing.
    std::unique_ptr<UiRuntime> runtime;
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    // (panel, entry) of the buttons clicked or `ui.press`ed, run on the next Update.
    std::vector<std::pair<std::string, std::string>> presses;
    std::optional<engine_api::UiTheme> applied;  // the theme on screen
    std::optional<engine_api::UiTheme> refused;  // a theme whose files failed, not tried again
    std::string theme_error;
    // The theme whose files are being read, and the script hold while they are not all there.
    std::optional<engine_api::UiTheme> loading;
    UiFileLoads theme_files;
    std::size_t files_seen = 0;
    std::optional<std::uint64_t> load_hold;  // PendingCommandWork's epoch when the hold started
    // The focused text field's caret (byte offset), and the fields submitted since the last Update.
    std::size_t caret = 0;
    // The page draws the caret and edits (browser inputs).
    bool page_fields = false;
    std::vector<std::pair<std::string, std::string>> submits;
    std::uint32_t theme_waits = 0;
    bool hidden = false;  // `ui.hide_all on`: nothing is drawn or clicked
    // Where the pointer last was, and the drop command lines waiting to run.
    std::optional<engine_api::UiVec2> pointer;
    std::vector<std::string> grid_drops;
    // Item icons: being read, on screen, and failed (path -> why).
    UiFileLoads icon_loads;
    std::set<std::string, std::less<>> icons;
    std::map<std::string, std::string, std::less<>> icon_errors;  // `ui.wait_theme_loaded` lines holding the script
};

// The grid windows' pointer system and commands (grids.cpp).
void install_grid_commands(engine_api::App& app);
// `ui.hide_all`, `input.pointer_move_to` and the asserts on what is drawn (extra_commands.cpp).
void install_extra_commands(engine_api::App& app);

// Text fields and click focus: commands and systems (text_fields.cpp).
void install_text_fields(engine_api::App& app);

// The grid windows where the pure layout puts them now.
[[nodiscard]] engine_api::GridLayout grid_layout(engine_api::World& world);

// The `ui.*` commands and their asserts.
void register_ui_commands(engine_api::App& app);

}  // namespace retreat::engine_ui
