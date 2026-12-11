// Frame cost of the whole demo UI, the same on both targets. The caller waits for the GPU by reading
// pixels back after it (as the renderer spike does).
#pragma once

#include <functional>

#include "app.hpp"

namespace retreat_spike_ui {

/// Milliseconds per frame of `frames` frames: still, or with an item dragged around (every frame
/// moves elements, so RmlUi lays out and re-batches).
[[nodiscard]] inline double frame_milliseconds(App& app, bool dragging, int frames,
                                               const std::function<double()>& now_ms) {
    if (dragging) {
        static_cast<void>(app.run_line("ui.drag_start bag sword"));
    }
    const double start = now_ms();
    for (int i = 0; i < frames; ++i) {
        if (dragging) {
            static_cast<void>(app.run_line("input.pointer_move " + std::to_string(500 + i % 200) + " 400"));
        }
        app.frame();
    }
    const double each = (now_ms() - start) / frames;
    if (dragging) {
        static_cast<void>(app.run_line("ui.drag_cancel"));
    }
    return each;
}

}  // namespace retreat_spike_ui
