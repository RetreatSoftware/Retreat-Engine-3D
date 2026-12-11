// The frame loop of an App: turns frames into fixed ticks. Owned by the platform layer (E3) or a test.
//
// A frame (`update`):
//   1. virtual time advances (RealTime mode: the real delta, clamped to the frame limit, scaled by the clock speed,
//      0 while paused; OneTickPerUpdate: exactly one timestep, 0 while paused),
//   2. PreUpdate,
//   3. fixed ticks (RealTime: while the accumulator holds a timestep, the overstep is kept for drawing;
//      OneTickPerUpdate: one tick unless paused), each App::run_fixed_tick(Live),
//   4. Update, PostUpdate, Last.
// Pausing VirtualTime therefore stops simulation time while frames keep running ("pending work costs no tick").
// The Rust build's quirk that the first scripted update runs no tick (Bevy starts its clock there) is kept for
// scripts, as an option: set_first_update_runs_no_tick(true) makes the first update after start() a clock start
// (no virtual time, no tick), so the N-th script line runs on tick N exactly as in migration/reference (E2).
#pragma once

#include <cstdint>
#include <expected>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/time.hpp"

namespace retreat::engine_core {

enum class TimeMode : std::uint8_t {
    // Interactive play and servers: ticks follow the (clamped) real frame time.
    RealTime,
    // Command scripts: exactly one fixed tick per update, whatever the real time (deterministic).
    OneTickPerUpdate
};

class AppRunner {
public:
    // Does not own the app; the app outlives the runner.
    explicit AppRunner(engine_api::App& app) : app_(app) {}

    // App::finish() then the Startup schedule. Call once, before update().
    [[nodiscard]] std::expected<void, engine_api::AppError> start();

    void set_mode(TimeMode mode) {
        mode_ = mode;
    }
    [[nodiscard]] TimeMode mode() const {
        return mode_;
    }

    // The first update after start() advances no virtual time and runs no fixed tick (every later update runs
    // as usual). Command scripts turn it on: it is how the Rust build's N-th line ran on tick N.
    void set_first_update_runs_no_tick(bool enabled) {
        first_update_runs_no_tick_ = enabled;
    }

    // One frame. `real_delta_ns` is the wall-clock time since the previous frame (ignored in OneTickPerUpdate
    // except for RealTime statistics, which the script's pending-work timeout reads: a driver that runs a script
    // passes the real delta anyway, or a stuck `snapshot` never times out). FatalError before start().
    void update(engine_api::DurationNs real_delta_ns);

    // Extra live ticks outside the accumulator (tick pacing's catch-up): TickKind::CatchUp, virtual time and
    // overstep untouched.
    void run_catch_up_ticks(std::uint32_t count);

private:
    engine_api::App& app_;
    TimeMode mode_ = TimeMode::RealTime;
    bool started_ = false;
    bool first_update_runs_no_tick_ = false;
    bool first_update_done_ = false;
};

}  // namespace retreat::engine_core
