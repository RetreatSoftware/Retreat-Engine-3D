// App: what a module's `install_<module>(App&)` function sees. Registration is explicit (no static
// registration) and collected: mistakes (duplicate ids, unknown references, cycles) are reported together by
// finish(), which must succeed before anything runs. After finish() nothing can be registered.
//
// Running: `run_schedule` runs one schedule's systems in their computed order; `run_fixed_tick` is the one
// definition of a simulation tick (advance FixedTime, run FixedFirst, FixedUpdate, FixedLast) that the driver,
// catch-up ticks and rollback replays all call. The frame loop (time modes, accumulation) is AppRunner in
// retreat_engine_core.
#pragma once

#include <array>
#include <expected>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/schedule.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

class App {
public:
    // Inserts FixedTime, VirtualTime, RealTime and TickContext, so modules and their tests can read them.
    App();

    [[nodiscard]] World& world() {
        return world_;
    }

    void add_system(Schedule schedule, SystemDesc system);
    void declare_set(Schedule schedule, SetDesc set);

    template <class T>
    T& insert_resource(T value) {
        return world_.insert_resource<T>(std::move(value));
    }

    // Runs `install_function(*this, args...)` once per `plugin_id`; a second install of the same id is an error
    // reported by finish().
    template <class Fn, class... Args>
    void install(std::string_view plugin_id, Fn&& install_function, Args&&... args) {
        if (begin_plugin(plugin_id)) {
            std::invoke(std::forward<Fn>(install_function), *this, std::forward<Args>(args)...);
        }
    }

    // Validates every registration and computes every schedule's order. Not finished on error.
    [[nodiscard]] std::expected<void, AppError> finish();
    [[nodiscard]] bool is_finished() const {
        return finished_;
    }

    // FatalError before finish().
    void run_schedule(Schedule schedule);
    // Starts a tick (FixedTime::begin_tick) and runs FixedFirst, FixedUpdate, FixedLast with TickContext set to
    // `kind` (restored to Live after).
    void run_fixed_tick(TickKind kind = TickKind::Live);

    // System ids of a schedule in run order (tests and diagnostics). Empty before finish().
    [[nodiscard]] std::vector<std::string> system_order(Schedule schedule) const;

private:
    struct ScheduleData {
        std::vector<SystemDesc> systems;
        std::vector<SetDesc> sets;
        std::vector<std::size_t> order;
    };

    [[nodiscard]] bool begin_plugin(std::string_view plugin_id);
    void require_not_finished(std::string_view what) const;
    [[nodiscard]] ScheduleData& data_of(Schedule schedule);
    [[nodiscard]] const ScheduleData& data_of(Schedule schedule) const;

    World world_;
    std::array<ScheduleData, all_schedules.size()> schedules_;
    std::set<std::string, std::less<>> system_and_set_ids_;
    std::set<std::string, std::less<>> plugin_ids_;
    std::vector<AppError> registration_errors_;
    bool finished_ = false;
    bool in_tick_ = false;
};

}  // namespace retreat::engine_api
