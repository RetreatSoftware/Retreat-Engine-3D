#include "retreat_engine_api/schedule.hpp"

namespace retreat::engine_api {

std::string_view schedule_name(Schedule schedule) {
    switch (schedule) {
        case Schedule::Startup:
            return "Startup";
        case Schedule::PreUpdate:
            return "PreUpdate";
        case Schedule::FixedFirst:
            return "FixedFirst";
        case Schedule::FixedUpdate:
            return "FixedUpdate";
        case Schedule::FixedLast:
            return "FixedLast";
        case Schedule::Update:
            return "Update";
        case Schedule::PostUpdate:
            return "PostUpdate";
        case Schedule::Last:
            return "Last";
    }
    return "UnknownSchedule";
}

}  // namespace retreat::engine_api
