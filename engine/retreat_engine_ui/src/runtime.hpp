// RmlUi itself: its process-wide runtime, the theme's files, one context and document, and the diff of the view onto
// it. Exists only in an app that draws.
#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_api/ui_theme.hpp"
#include "retreat_engine_render/renderer.hpp"
#include "retreat_engine_ui/ui.hpp"
#include "retreat_engine_ui/view.hpp"

namespace retreat::engine_ui {

class UiRuntime {
public:
    // FatalError when another one exists (RmlUi is process-wide) or RmlUi cannot start.
    UiRuntime(engine_gpu::GpuDevice& device, AssetReader assets);
    UiRuntime(const UiRuntime&) = delete;
    UiRuntime& operator=(const UiRuntime&) = delete;
    UiRuntime(UiRuntime&&) = delete;
    UiRuntime& operator=(UiRuntime&&) = delete;
    ~UiRuntime();

    // Loads the theme's fonts and art and rebuilds the document. On an error the previous look stays; the message
    // names the file.
    [[nodiscard]] std::expected<void, std::string> apply_theme(const engine_api::UiTheme& theme);
    // Diffs the view onto the document and lets RmlUi lay it out. The size is in logical pixels.
    void sync(const ViewNode& view, std::uint32_t width, std::uint32_t height);
    void draw(engine_render::Renderer& renderer);

    void pointer_move(float x, float y);
    void pointer_button(bool down);
    void pointer_leave();
    // Whether the pointer is over a button.
    [[nodiscard]] bool pointer_over_ui() const;
    // The (panel, entry) of every button clicked since the last call.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> take_clicks();
    // RmlUi's warnings and errors since the last call.
    [[nodiscard]] std::vector<std::string> take_messages();

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace retreat::engine_ui
