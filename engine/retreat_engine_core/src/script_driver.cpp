#include "retreat_engine_core/script_driver.hpp"

#include <chrono>

#include "retreat_engine_core/app_exit.hpp"
#include "retreat_engine_core/app_runner.hpp"

namespace retreat::engine_core {

std::expected<ScriptRunSummary, engine_api::AppError> run_script_headless(engine_api::App& app,
                                                                          std::uint64_t max_updates) {
    AppRunner runner(app);
    runner.set_mode(TimeMode::OneTickPerUpdate);
    runner.set_first_update_runs_no_tick(true);
    if (const auto started = runner.start(); !started) {
        return std::unexpected(started.error());
    }
    engine_api::World& world = app.world();
    ScriptRunSummary summary;
    auto previous = std::chrono::steady_clock::now();
    while (summary.updates < max_updates) {
        const auto now = std::chrono::steady_clock::now();
        const auto real_delta = std::chrono::duration_cast<std::chrono::nanoseconds>(now - previous).count();
        previous = now;
        runner.update(real_delta);
        ++summary.updates;
        const auto progress = script_progress(world);
        const AppExitRequest* exit = world.try_resource<AppExitRequest>();
        summary.exit_requested = exit != nullptr && exit->requested;
        summary.exit_code = exit != nullptr ? exit->code : 0;
        if (progress && progress->kind != ScriptProgress::Kind::Running) {
            summary.outcome = progress->kind;
            summary.failure = progress->failure;
            break;
        }
        if (summary.exit_requested) {
            break;
        }
    }
    if (summary.updates >= max_updates) {
        const auto progress = script_progress(world);
        if (!progress || progress->kind == ScriptProgress::Kind::Running) {
            summary.outcome = ScriptProgress::Kind::Failed;
            summary.failure = "the script did not finish within " + std::to_string(max_updates) + " updates";
        }
    }
    summary.ticks = world.resource<engine_api::FixedTime>().tick();
    return summary;
}

}  // namespace retreat::engine_core
