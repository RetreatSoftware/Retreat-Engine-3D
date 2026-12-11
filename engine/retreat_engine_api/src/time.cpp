#include "retreat_engine_api/time.hpp"

#include <cmath>

namespace retreat::engine_api {

float FixedTime::overstep_fraction() const {
    return static_cast<float>(overstep_ns_) / static_cast<float>(timestep_ns_);
}

float FixedTime::timestep_seconds() const {
    return static_cast<float>(timestep_ns_) / 1.0e9F;
}

void FixedTime::begin_tick() {
    ++tick_;
    elapsed_ns_ += timestep_ns_;
}

void FixedTime::set_tick(std::uint64_t tick) {
    tick_ = tick;
    elapsed_ns_ = static_cast<DurationNs>(tick) * timestep_ns_;
}

void FixedTime::set_overstep_ns(DurationNs overstep_ns) {
    overstep_ns_ = overstep_ns;
}

std::expected<void, TimeError> FixedTime::set_timestep_ns(DurationNs timestep_ns) {
    if (timestep_ns <= 0) {
        return std::unexpected(
            TimeError{.code = TimeErrorCode::InvalidTimestep,
                      .message = "the fixed timestep must be above 0 ns (the default is 15625000, 1/64 s), got " +
                                 std::to_string(timestep_ns)});
    }
    timestep_ns_ = timestep_ns;
    elapsed_ns_ = static_cast<DurationNs>(tick_) * timestep_ns_;
    return {};
}

std::expected<void, TimeError> VirtualTime::set_speed(float speed) {
    if (!std::isfinite(speed) || speed < 0.0F || speed > max_clock_speed) {
        return std::unexpected(TimeError{.code = TimeErrorCode::InvalidSpeed,
                                         .message = "the clock speed must be a number from 0 to " +
                                                    std::to_string(max_clock_speed) + ", got " +
                                                    std::to_string(speed)});
    }
    speed_ = speed;
    return {};
}

std::expected<void, TimeError> VirtualTime::set_max_frame_delta_ns(DurationNs max_frame_delta_ns) {
    if (max_frame_delta_ns <= 0 || max_frame_delta_ns > max_allowed_frame_delta_ns) {
        return std::unexpected(TimeError{.code = TimeErrorCode::InvalidMaxDelta,
                                         .message = "the frame delta limit must be from 1 to " +
                                                    std::to_string(max_allowed_frame_delta_ns) + " ns, got " +
                                                    std::to_string(max_frame_delta_ns)});
    }
    max_frame_delta_ns_ = max_frame_delta_ns;
    return {};
}

DurationNs VirtualTime::scale_real_delta(DurationNs real_delta_ns) const {
    if (paused_ || real_delta_ns <= 0) {
        return 0;
    }
    const DurationNs clamped = real_delta_ns < max_frame_delta_ns_ ? real_delta_ns : max_frame_delta_ns_;
    if (speed_ == 1.0F) {
        return clamped;
    }
    // Both factors are bounded (<= 10 s, <= 16), so the product fits and the conversion cannot overflow.
    return static_cast<DurationNs>(std::llround(static_cast<double>(clamped) * static_cast<double>(speed_)));
}

void VirtualTime::advance(DurationNs delta_ns) {
    delta_ns_ = delta_ns;
    elapsed_ns_ += delta_ns;
}

void RealTime::advance(DurationNs delta_ns) {
    ++frame_count_;
    delta_ns_ = delta_ns;
    elapsed_ns_ += delta_ns;
}

}  // namespace retreat::engine_api
