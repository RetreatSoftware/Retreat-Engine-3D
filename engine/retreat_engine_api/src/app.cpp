#include "retreat_engine_api/app.hpp"

#include <utility>

#include "retreat_engine_api/schedule_order.hpp"

namespace retreat::engine_api {

namespace {

std::size_t schedule_index(Schedule schedule) {
    return static_cast<std::size_t>(schedule);
}

}  // namespace

App::App() {
    world_.insert_resource(FixedTime{});
    world_.insert_resource(VirtualTime{});
    world_.insert_resource(RealTime{});
    world_.insert_resource(TickContext{});
}

App::ScheduleData& App::data_of(Schedule schedule) {
    return schedules_.at(schedule_index(schedule));
}

const App::ScheduleData& App::data_of(Schedule schedule) const {
    return schedules_.at(schedule_index(schedule));
}

void App::require_not_finished(std::string_view what) const {
    if (finished_) {
        throw FatalError("cannot " + std::string(what) +
                         " after App::finish(): register everything in install functions, before finish()");
    }
}

void App::add_system(Schedule schedule, SystemDesc system) {
    require_not_finished("add system `" + system.id + "`");
    if (system.run == nullptr) {
        registration_errors_.push_back(AppError{.code = AppErrorCode::MissingFunction,
                                                .message = "system `" + system.id + "` has no function to run"});
        return;
    }
    if (!system_and_set_ids_.insert(system.id).second) {
        registration_errors_.push_back(
            AppError{.code = AppErrorCode::DuplicateSystem,
                     .message = "the id `" + system.id +
                                "` is registered twice (systems and sets share one id space); use "
                                "the module's name as a prefix"});
        return;
    }
    data_of(schedule).systems.push_back(std::move(system));
}

void App::declare_set(Schedule schedule, SetDesc set) {
    require_not_finished("declare set `" + set.id + "`");
    if (!system_and_set_ids_.insert(set.id).second) {
        registration_errors_.push_back(
            AppError{.code = AppErrorCode::DuplicateSet,
                     .message = "the id `" + set.id + "` is registered twice (systems and sets share one id space)"});
        return;
    }
    data_of(schedule).sets.push_back(std::move(set));
}

bool App::begin_plugin(std::string_view plugin_id) {
    require_not_finished("install plugin `" + std::string(plugin_id) + "`");
    if (!plugin_ids_.emplace(plugin_id).second) {
        registration_errors_.push_back(
            AppError{.code = AppErrorCode::DuplicatePlugin,
                     .message = "plugin `" + std::string(plugin_id) + "` is installed twice; install it once"});
        return false;
    }
    return true;
}

std::expected<void, AppError> App::finish() {
    if (finished_) {
        return {};
    }
    std::vector<AppError> errors = registration_errors_;
    for (const Schedule schedule : all_schedules) {
        ScheduleData& data = data_of(schedule);
        auto order = compute_system_order(schedule, data.systems, data.sets);
        if (order) {
            data.order = std::move(*order);
        } else {
            errors.push_back(order.error());
        }
    }
    if (!errors.empty()) {
        std::string message;
        for (const AppError& error : errors) {
            message += error.message + "\n";
        }
        return std::unexpected(AppError{.code = errors.front().code, .message = std::move(message)});
    }
    finished_ = true;
    return {};
}

void App::run_schedule(Schedule schedule) {
    if (!finished_) {
        throw FatalError("App::finish() must succeed before running schedule " + std::string(schedule_name(schedule)));
    }
    const ScheduleData& data = data_of(schedule);
    for (const std::size_t index : data.order) {
        data.systems[index].run(world_);
    }
}

void App::run_fixed_tick(TickKind kind) {
    if (!finished_) {
        throw FatalError("App::finish() must succeed before running a fixed tick");
    }
    // Restores the previous kind even when a system throws.
    struct KindGuard {
        TickContext& context;
        TickKind previous;
        ~KindGuard() {
            context.kind = previous;
        }
    };
    auto& context = world_.resource<TickContext>();
    if (in_tick_) {
        throw FatalError("run_fixed_tick was called from inside a tick: replays run between ticks (PreUpdate)");
    }
    struct RunningGuard {
        bool& running;
        ~RunningGuard() {
            running = false;
        }
    };
    in_tick_ = true;
    const RunningGuard running{.running = in_tick_};
    const KindGuard guard{.context = context, .previous = context.kind};
    world_.resource<FixedTime>().begin_tick();
    context.kind = kind;
    run_schedule(Schedule::FixedFirst);
    run_schedule(Schedule::FixedUpdate);
    run_schedule(Schedule::FixedLast);
}

std::vector<std::string> App::system_order(Schedule schedule) const {
    const ScheduleData& data = data_of(schedule);
    std::vector<std::string> ids;
    ids.reserve(data.order.size());
    for (const std::size_t index : data.order) {
        ids.push_back(data.systems[index].id);
    }
    return ids;
}

}  // namespace retreat::engine_api
