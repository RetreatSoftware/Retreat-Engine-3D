// Continuous input: mouse look, analog axes and cursor capture (port of retreat_engine_api/src/analog_input.rs).
// The engine fills these from the devices (retreat_engine_input); modules only read them.
//
// Reaching the server: inputs are command lines. A client module reads AnalogInput in FixedUpdate (after the set
// `input.actions`), turns it into numbers and queues a command line each tick; the same line runs on the client
// (prediction), the server and every replay. Send absolute view angles, not deltas, and validate the numbers in the
// command (`inf` and `nan` parse as floats).
//
// Look is the mouse movement in raw counts since the previous fixed tick (x right, y down), counted only while the
// cursor is captured (or added by `input.look`). Axes are named values in -1..=1 declared with register_axis over
// two held actions, so keys are rebound with `input.bind`; `input.set_axis` overrides one.
#pragma once

#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_coresdk_math/vec2.hpp"
#include "retreat_engine_api/app.hpp"

namespace retreat::engine_api {

struct InputAxis {
    // Unique id, one word (`walk_x`).
    std::string id;
    // The action that pushes towards -1.
    std::string negative_action;
    // The action that pushes towards +1.
    std::string positive_action;
};

// A resource.
class AnalogInput {  // NOLINT(bugprone-exception-escape): moving a std::set or std::map may allocate
public:
    // Mouse movement since the previous fixed tick.
    [[nodiscard]] coresdk_math::Vec2 look() const {
        return look_;
    }
    // The axis value in -1..=1; 0 for an unknown id.
    [[nodiscard]] float axis(std::string_view id) const;
    // Every declared axis, in id order.
    [[nodiscard]] std::vector<InputAxis> declared_axes() const;

    // FatalError when the id is empty, has spaces or is already registered.
    void add_axis(InputAxis axis);
    // Adds mouse movement that the next tick reports. Called by the engine.
    void add_look(coresdk_math::Vec2 delta);
    // Overrides an axis until nullopt is given.
    [[nodiscard]] std::expected<void, std::string> force_axis(std::string_view id, std::optional<float> value);

    // Starts a tick: the pending movement becomes look() and every axis is recomputed. Called by the engine once per
    // live fixed tick. `is_action_held` answers for an action id.
    template <class IsHeld>
    void update(const IsHeld& is_action_held) {
        look_ = pending_look_;
        pending_look_ = coresdk_math::Vec2{};
        for (auto& [id, entry] : axes_) {
            const float positive = is_action_held(entry.declared.positive_action) ? 1.0F : 0.0F;
            const float negative = is_action_held(entry.declared.negative_action) ? 1.0F : 0.0F;
            entry.value = entry.forced.value_or(positive - negative);
        }
    }

private:
    struct Entry {
        InputAxis declared;
        float value = 0.0F;
        std::optional<float> forced;
    };

    coresdk_math::Vec2 pending_look_;
    coresdk_math::Vec2 look_;
    std::map<std::string, Entry, std::less<>> axes_;
};

// Declares an axis (and the input contract, see add_input_contract). Its two actions must be registered by the time
// the app starts.
void register_axis(App& app, InputAxis axis);

// Cursor capture for mouse look (a resource): set `wanted` (or run `input.capture_cursor` / `input.release_cursor`);
// the engine hides and locks the cursor. A browser grants the lock only after a click: while wanted and not granted
// the next click asks again; when the platform takes the lock away (Escape in a browser, lost focus) the engine sets
// `wanted` back to false. Without a window `captured` follows `wanted`.
struct CursorCapture {
    bool wanted = false;
    bool captured = false;

    [[nodiscard]] bool operator==(const CursorCapture&) const = default;
};

}  // namespace retreat::engine_api
