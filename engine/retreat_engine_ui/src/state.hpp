// What the UI's commands and systems share (a resource).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/ui_theme.hpp"
#include "runtime.hpp"

namespace retreat::engine_ui {

struct UiState {
    // Null in an app that draws nothing.
    std::unique_ptr<UiRuntime> runtime;
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    // (panel, entry) of the buttons clicked or `ui.press`ed, run on the next Update.
    std::vector<std::pair<std::string, std::string>> presses;
    std::optional<engine_api::UiTheme> applied;  // the theme on screen
    std::optional<engine_api::UiTheme> refused;  // a theme whose files failed, not tried again
    std::string theme_error;
    std::uint32_t theme_waits = 0;  // `ui.wait_theme_loaded` lines holding the script
};

// The `ui.*` commands and their asserts.
void register_ui_commands(engine_api::App& app);

}  // namespace retreat::engine_ui
