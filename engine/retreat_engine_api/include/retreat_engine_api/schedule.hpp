// Schedules and system descriptions. Systems are plain functions on the whole World (single-threaded,
// exclusive, no parallel scheduler: native and wasm run the same order). A plain function pointer, not
// std::function: a capturing lambda would hide state outside the World, where snapshots and `state.hash`
// cannot see it. Configuration lives in resources.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace retreat::engine_api {

class World;

// In the order a frame runs them (see App / AppRunner):
//   Startup once; then per frame: PreUpdate, [FixedFirst, FixedUpdate, FixedLast] per fixed tick, Update,
//   PostUpdate, Last. To add a schedule: add it here, to `all_schedules` and `schedule_name`.
enum class Schedule : std::uint8_t { Startup, PreUpdate, FixedFirst, FixedUpdate, FixedLast, Update, PostUpdate, Last };

inline constexpr std::array<Schedule, 8> all_schedules = {
    Schedule::Startup,   Schedule::PreUpdate, Schedule::FixedFirst, Schedule::FixedUpdate,
    Schedule::FixedLast, Schedule::Update,    Schedule::PostUpdate, Schedule::Last};

[[nodiscard]] std::string_view schedule_name(Schedule schedule);

using SystemFn = void (*)(World&);

// A system. `id` is unique in the whole app and greppable ("physics.step"). `in_sets`, `after` and `before`
// name systems or sets of the SAME schedule; naming a set means every member.
struct SystemDesc {
    std::string id;
    SystemFn run = nullptr;
    std::vector<std::string> in_sets;
    std::vector<std::string> after;
    std::vector<std::string> before;
};

// A named group of systems ("input.actions"), declared by the module that owns the order contract so other
// modules can place their systems relative to it. A set can be ordered against systems and other sets.
struct SetDesc {
    std::string id;
    std::vector<std::string> after;
    std::vector<std::string> before;
};

// Writing every field of a designated initializer is required by -Werror, so these are the one way to build
// a description: `system_desc("physics.step", &step, {"input.actions"})` (after, before, in_sets are optional).
[[nodiscard]] inline SystemDesc system_desc(std::string id, SystemFn run, std::vector<std::string> after = {},
                                            std::vector<std::string> before = {},
                                            std::vector<std::string> in_sets = {}) {
    return SystemDesc{.id = std::move(id),
                      .run = run,
                      .in_sets = std::move(in_sets),
                      .after = std::move(after),
                      .before = std::move(before)};
}

[[nodiscard]] inline SetDesc set_desc(std::string id, std::vector<std::string> after = {},
                                      std::vector<std::string> before = {}) {
    return SetDesc{.id = std::move(id), .after = std::move(after), .before = std::move(before)};
}

enum class AppErrorCode : std::uint8_t {
    DuplicateSystem,
    DuplicateSet,
    DuplicatePlugin,
    UnknownReference,
    OrderCycle,
    MissingFunction
};

struct AppError {
    AppErrorCode code = AppErrorCode::DuplicateSystem;
    std::string message;
};

}  // namespace retreat::engine_api
