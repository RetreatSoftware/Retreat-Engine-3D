// Time resources. All simulation time is integer nanoseconds: no float accumulation, same bits on every
// machine. Modules read time as `world.resource<const FixedTime>()`; only the driver (AppRunner in
// retreat_engine_core) and the net/rollback code call the mutating functions.
#pragma once

#include <cstdint>
#include <expected>
#include <string>

namespace retreat::engine_api {

using DurationNs = std::int64_t;

// 1/64 s, as the Rust build (Bevy's default fixed timestep). Exactly 15,625,000 ns.
inline constexpr DurationNs default_fixed_timestep_ns = 15'625'000;
// Bevy caps one frame at 250 ms (16 ticks); a client sets 1 s (CLIENT_MAX_FRAME_TIME).
inline constexpr DurationNs default_max_frame_delta_ns = 250'000'000;
inline constexpr DurationNs max_allowed_frame_delta_ns = 10'000'000'000;
inline constexpr float max_clock_speed = 16.0F;

enum class TimeErrorCode : std::uint8_t { InvalidTimestep, InvalidSpeed, InvalidMaxDelta };

struct TimeError {
    TimeErrorCode code = TimeErrorCode::InvalidTimestep;
    std::string message;
};

// Simulation time: the fixed ticks. `tick()` counts ticks STARTED, including the running one, as Bevy's
// fixed clock does: inside the first tick's systems tick() is 1 and elapsed_ns() is one timestep; outside a
// tick it is the number of completed ticks. A rewind restores simulation time (set_tick), never frame time:
// the overstep is left alone ("Even motion on screen" fix of the Rust build).
class FixedTime {
public:
    [[nodiscard]] std::uint64_t tick() const {
        return tick_;
    }
    [[nodiscard]] DurationNs timestep_ns() const {
        return timestep_ns_;
    }
    [[nodiscard]] DurationNs elapsed_ns() const {
        return elapsed_ns_;
    }
    // Frame time not yet turned into ticks, 0 <= overstep < timestep. For drawing between ticks only.
    [[nodiscard]] DurationNs overstep_ns() const {
        return overstep_ns_;
    }
    [[nodiscard]] float overstep_fraction() const;
    [[nodiscard]] float timestep_seconds() const;

    // Driver and rollback only.
    void begin_tick();
    // Sets the tick number and the elapsed time that goes with it; never touches the overstep. Used by a
    // restore to the snapshot's tick and by tick pacing to jump the tick number.
    void set_tick(std::uint64_t tick);
    void set_overstep_ns(DurationNs overstep_ns);
    [[nodiscard]] std::expected<void, TimeError> set_timestep_ns(DurationNs timestep_ns);

    [[nodiscard]] bool operator==(const FixedTime&) const = default;

private:
    std::uint64_t tick_ = 0;
    DurationNs timestep_ns_ = default_fixed_timestep_ns;
    DurationNs elapsed_ns_ = 0;
    DurationNs overstep_ns_ = 0;
};

// The clock real frame time passes through before it becomes ticks. Pausing it holds simulation time while
// frames keep running (pending command work, a hidden tab). Speed and the frame clamp only matter in real-time mode.
class VirtualTime {
public:
    [[nodiscard]] bool paused() const {
        return paused_;
    }
    [[nodiscard]] float speed() const {
        return speed_;
    }
    [[nodiscard]] DurationNs max_frame_delta_ns() const {
        return max_frame_delta_ns_;
    }
    [[nodiscard]] DurationNs elapsed_ns() const {
        return elapsed_ns_;
    }
    // Virtual time that passed in the last update.
    [[nodiscard]] DurationNs delta_ns() const {
        return delta_ns_;
    }

    void pause() {
        paused_ = true;
    }
    void resume() {
        paused_ = false;
    }
    [[nodiscard]] std::expected<void, TimeError> set_speed(float speed);
    [[nodiscard]] std::expected<void, TimeError> set_max_frame_delta_ns(DurationNs max_frame_delta_ns);
    // Driver only: what a real frame of `real_delta_ns` is worth now (0 when paused; clamped, then scaled).
    [[nodiscard]] DurationNs scale_real_delta(DurationNs real_delta_ns) const;
    void advance(DurationNs delta_ns);

private:
    bool paused_ = false;
    float speed_ = 1.0F;
    DurationNs max_frame_delta_ns_ = default_max_frame_delta_ns;
    DurationNs elapsed_ns_ = 0;
    DurationNs delta_ns_ = 0;
};

// Wall-clock frame information for what is NOT simulation (timeouts of pending work, frame-gap limits,
// `perf.frame_time`). Never read it in a system that changes simulation state. Written by the driver.
class RealTime {
public:
    [[nodiscard]] std::uint64_t frame_count() const {
        return frame_count_;
    }
    [[nodiscard]] DurationNs delta_ns() const {
        return delta_ns_;
    }
    [[nodiscard]] DurationNs elapsed_ns() const {
        return elapsed_ns_;
    }
    void advance(DurationNs delta_ns);

private:
    std::uint64_t frame_count_ = 0;
    DurationNs delta_ns_ = 0;
    DurationNs elapsed_ns_ = 0;
};

// What kind of fixed tick is running. The driver sets it around every tick. Screen-only clocks (animation time)
// run only on Live ticks ("anything advanced per tick for the screen skips replayed and catch-up ticks"); the
// script runner skips only Replay ticks (catch-up ticks run script lines, as in the Rust build). Replay is set by
// rollback code.
enum class TickKind : std::uint8_t { Live, CatchUp, Replay };

struct TickContext {
    TickKind kind = TickKind::Live;
    [[nodiscard]] bool is_live() const {
        return kind == TickKind::Live;
    }
};

}  // namespace retreat::engine_api
