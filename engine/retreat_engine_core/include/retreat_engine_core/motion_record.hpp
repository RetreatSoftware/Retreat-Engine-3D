// Measuring how evenly an entity moves ON SCREEN: where it is drawn in every frame, against frame time (Rust:
// `motion_record.rs`). Motion that is even in the simulation can still stutter on screen (frame rate against tick
// rate, network arrival, a camera updated late); this is how an agent sees it.
//
// Time is what the viewer sees: wall-clock frame time, or one fixed step per frame under a deterministic script.
//
// - `motion.record <name> <label> <frames>`: records the next `frames` frames of `<name>` (and of the first camera)
//   into `target/motion/<label>.csv` (native) and logs a summary. It does not block the script: wait with
//   `wait_until <ticks> assert.motion_recorded <label>`.
// - `assert.motion_recorded <label>`.
// - `assert.motion_even <label> <max_error_ms>`: over the part of the recording in which the entity moved, its drawn
//   position is never further from constant-speed motion than the distance it covers in `max_error_ms`. For a
//   straight walk at constant speed only.
#pragma once

#include <cstddef>
#include <optional>
#include <span>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/app.hpp"

namespace retreat::engine_core {

/// One drawn frame.
struct MotionSample {
    /// Frame time, seconds.
    double time = 0.0;
    /// Where the entity was drawn.
    coresdk_math::Vec3 position{};
    /// Where the first camera was and looked (zero without one).
    coresdk_math::Vec3 camera{};
    coresdk_math::Vec3 forward{};
    /// `NetViewTick` (0 without one).
    double view_tick = 0.0;
    /// How far into the next fixed tick the frame was.
    float overstep = 0.0F;
    /// Where the entity's front points, radians about the up axis (0 is -Z).
    float yaw = 0.0F;
};

/// How even a recorded walk was.
struct MotionStats {
    std::size_t frames = 0;
    double frames_per_second = 0.0;
    /// Units per second of the best constant-speed fit.
    double speed = 0.0;
    /// Root mean square and largest distance from that fit, as time at that speed (ms).
    double rms_error_ms = 0.0;
    double max_error_ms = 0.0;
    /// Frames whose own speed was under half or over one and a half times the fit's.
    std::size_t uneven_frames = 0;
    /// Frames in which the entity went backwards.
    std::size_t backward_frames = 0;
};

/// Judges the moving part of `samples`. Nothing when it moved too little.
[[nodiscard]] std::optional<MotionStats> motion_stats(std::span<const MotionSample> samples);

/// Part of the engine's runtime; needs install_engine_commands and install_view.
void install_motion_record(engine_api::App& app);

}  // namespace retreat::engine_core
