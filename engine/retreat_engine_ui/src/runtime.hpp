// RmlUi itself: its process-wide runtime, the theme's files, one context and document, and the diff of the view onto
// it. Exists only in an app that draws.
#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_api/ui_theme.hpp"
#include "retreat_engine_render/renderer.hpp"
#include "retreat_engine_ui/ui.hpp"
#include "retreat_engine_ui/view.hpp"

namespace retreat::engine_ui {

// The bytes of one of the theme's files, or why it cannot be read.
using AssetReader = std::function<std::expected<std::vector<std::uint8_t>, std::string>(std::string_view)>;

// The bytes of one of the theme's files, or why it cannot be read.
using AssetReader = std::function<std::expected<std::vector<std::uint8_t>, std::string>(std::string_view)>;

class UiRuntime {
public:
    // FatalError when another one exists (RmlUi is process-wide) or RmlUi cannot start.
    explicit UiRuntime(engine_gpu::GpuDevice& device);
    UiRuntime(const UiRuntime&) = delete;
    UiRuntime& operator=(const UiRuntime&) = delete;
    UiRuntime(UiRuntime&&) = delete;
    UiRuntime& operator=(UiRuntime&&) = delete;
    ~UiRuntime();

    // Takes the theme's fonts and art from `files` and rebuilds the document. On an error the previous look stays; the
    // message names the file.
    [[nodiscard]] std::expected<void, std::string> apply_theme(const engine_api::UiTheme& theme,
                                                               const AssetReader& files);
    // Diffs the view onto the document and lets RmlUi lay it out. The size is in logical pixels.
    void sync(const ViewNode& view, std::uint32_t width, std::uint32_t height);
    void draw(engine_render::Renderer& renderer);
    // Makes an item icon (a PNG) drawable as `asset/<path>`; the error says what is wrong with it.
    [[nodiscard]] std::expected<void, std::string> add_icon(const std::string& path, std::span<const std::uint8_t> png);

    void pointer_move(float x, float y);
    void pointer_button(bool down);
    void pointer_leave();
    // The (panel, entry) of every button clicked since the last call.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> take_clicks();
    // RmlUi's warnings and errors since the last call.
    [[nodiscard]] std::vector<std::string> take_messages();

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace retreat::engine_ui
