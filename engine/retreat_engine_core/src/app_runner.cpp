#include "retreat_engine_core/app_runner.hpp"

#include <string>

namespace retreat::engine_core {

using engine_api::DurationNs;
using engine_api::FatalError;
using engine_api::FixedTime;
using engine_api::RealTime;
using engine_api::Schedule;
using engine_api::TickKind;
using engine_api::VirtualTime;

std::expected<void, engine_api::AppError> AppRunner::start() {
    if (started_) {
        return {};
    }
    if (const auto finished = app_.finish(); !finished) {
        return finished;
    }
    app_.run_schedule(Schedule::Startup);
    started_ = true;
    first_update_done_ = false;
    return {};
}

void AppRunner::update(DurationNs real_delta_ns) {
    if (!started_) {
        throw FatalError("AppRunner::start() must succeed before update()");
    }
    engine_api::World& world = app_.world();
    auto& fixed = world.resource<FixedTime>();
    auto& virtual_time = world.resource<VirtualTime>();
    const DurationNs real_delta = real_delta_ns < 0 ? 0 : real_delta_ns;
    world.resource<RealTime>().advance(real_delta);

    // Decided once per frame, before PreUpdate: a system that pauses or resumes affects the next frame.
    const bool starts_clock = first_update_runs_no_tick_ && !first_update_done_;
    first_update_done_ = true;
    const bool ticking = !virtual_time.paused() && !starts_clock;
    DurationNs virtual_delta = 0;
    if (ticking) {
        virtual_delta =
            mode_ == TimeMode::OneTickPerUpdate ? fixed.timestep_ns() : virtual_time.scale_real_delta(real_delta);
    }
    virtual_time.advance(virtual_delta);

    app_.run_schedule(Schedule::PreUpdate);
    if (mode_ == TimeMode::OneTickPerUpdate) {
        if (ticking) {
            app_.run_fixed_tick(TickKind::Live);
        }
    } else {
        DurationNs accumulated = fixed.overstep_ns() + virtual_delta;
        while (accumulated >= fixed.timestep_ns()) {
            accumulated -= fixed.timestep_ns();
            app_.run_fixed_tick(TickKind::Live);
        }
        fixed.set_overstep_ns(accumulated);
    }
    app_.run_schedule(Schedule::Update);
    app_.run_schedule(Schedule::PostUpdate);
    app_.run_schedule(Schedule::Last);
}

void AppRunner::run_catch_up_ticks(std::uint32_t count) {
    if (!started_) {
        throw FatalError("AppRunner::start() must succeed before run_catch_up_ticks()");
    }
    for (std::uint32_t done = 0; done < count; ++done) {
        app_.run_fixed_tick(TickKind::CatchUp);
    }
}

}  // namespace retreat::engine_core
