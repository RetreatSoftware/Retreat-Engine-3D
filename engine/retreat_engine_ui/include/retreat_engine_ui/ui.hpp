// The engine side of the UI toolkit (port of retreat_engine/src/ui_panels.rs, ui_hud.rs, ui_hud_boxes.rs and
// ui_theme.rs): the `ui.*` commands, the F1 debug panels, and drawing with RmlUi.
//
// Modules never see this library: they declare panels, widgets and a theme through retreat_engine_api. What is shown
// is computed from those each frame (view.hpp) and diffed onto RmlUi's document, only in an app that draws.
//
// One frame:
//   PreUpdate   ui.pointer     the frame's input events go to RmlUi; InputGate::pointer_over_ui is written
//   Update      ui.run_presses the buttons clicked or `ui.press`ed run their command lines
//   PostUpdate  ui.sync        theme files applied, the view diffed onto the document, RmlUi updated
//   (the render host then calls draw_ui, which adds the draws to the renderer's "ui" pass)
#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_render/renderer.hpp"

namespace retreat::engine_ui {

// The bytes of a file in the app's assets folder (a relative path with `/`), or why it cannot be read.
using AssetReader = std::function<std::expected<std::vector<std::uint8_t>, std::string>(std::string_view)>;

// The reader of a folder. A path that is absolute or leaves the folder is refused.
[[nodiscard]] AssetReader folder_asset_reader(std::string folder);

// Where a theme's fonts and art are read from when UiSetup gives no reader (a resource the game may change).
struct UiAssetFolder {
    std::string path = "assets";
};

struct UiSetup {
    // Null: the app draws nothing; commands act on the model alone and RmlUi is not started.
    engine_gpu::GpuDevice* device = nullptr;
    AssetReader assets;
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    // PostUpdate systems that draw the UI: the view is synced before them.
    std::vector<std::string> draw_systems{};
};

// Installs the UI (install id `engine.ui`). Requires install_engine_commands and input. An app that draws may hold
// only one at a time (RmlUi is process-wide): a second one fails with a FatalError.
void install_ui(engine_api::App& app, UiSetup setup);

// The view (window, canvas) is now this size: the UI lays out again.
void set_ui_viewport(engine_api::World& world, std::uint32_t width, std::uint32_t height);

// Adds this frame's UI to the renderer's "ui" pass. Nothing without install_ui or a device.
void draw_ui(engine_api::World& world, engine_render::Renderer& renderer);

}  // namespace retreat::engine_ui
