// `perf.*` and the count asserts (port of `perf.rs`): the same ids, usages, log lines and messages.
// "Visible meshes" are the meshes the view holds (in the frustum and not hidden), whether or not this frame draws
// (a headless run draws only when a snapshot asks). Frame time is wall clock between frames, the one number that
// depends on the machine.
#include <chrono>
#include <cstdint>
#include <format>
#include <set>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_assets/assets.hpp"
#include "retreat_engine_assets/prefab.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/frame_times.hpp"
#include "retreat_engine_platform/render_host.hpp"

namespace retreat::engine_platform {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::World;
using engine_core::FrameTimes;

namespace {

/// A resource.
struct PerfClock {  // NOLINT(bugprone-exception-escape): the implicit move of FrameTimes (a deque)
    FrameTimes times{};
    std::chrono::steady_clock::time_point last{};
    bool started = false;
};

void record_frame_time(World& world) {
    auto& clock = world.resource<PerfClock>();
    const auto now = std::chrono::steady_clock::now();
    if (clock.started) {
        clock.times.record(std::chrono::duration<double, std::milli>(now - clock.last).count());
    }
    clock.last = now;
    clock.started = true;
}

CommandResult frame_time_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const auto summary = world.resource<PerfClock>().times.summary();
    engine_core::log_info(world, summary ? std::format("perf-frame-time frames={} avg_ms={:.3f} max_ms={:.3f}",
                                                       summary->frames, summary->average_ms, summary->max_ms)
                                         : std::string("perf-frame-time frames=0 (no frame has been measured yet)"));
    return CommandOutcome::proceed();
}

CommandResult counts_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    engine_core::log_info(world,
                          std::format("perf-counts entities={} meshes={} visible_meshes={}", world.entity_count(),
                                      world.count<engine_assets::MeshRenderer>(), visible_mesh_count(world)));
    return CommandOutcome::proceed();
}

// The assets something in the world holds now: freed art shows as these going down.
CommandResult assets_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    std::set<const engine_assets::ModelData*> models;
    for (const engine_api::Entity entity : world.holders_of<engine_assets::ModelInstance>()) {
        models.insert(world.get<const engine_assets::ModelInstance>(entity).data.get());
    }
    std::set<std::uint64_t> meshes;
    std::set<std::uint64_t> materials;
    std::set<std::uint64_t> images;
    world.for_each_unordered<engine_assets::MeshRenderer>(
        [&](engine_api::Entity, const engine_assets::MeshRenderer& drawn) {
            if (drawn.mesh != nullptr) {
                meshes.insert(drawn.mesh->id);
            }
            if (drawn.material == nullptr) {
                return;
            }
            materials.insert(drawn.material->id);
            for (const auto* ref : {&drawn.material->base_texture, &drawn.material->emissive_texture}) {
                if (ref->texture != nullptr) {
                    images.insert(ref->texture->id);
                }
            }
        });
    engine_core::log_info(world, std::format("perf-assets prefabs={} scenes={} meshes={} materials={} images={}",
                                             engine_assets::prefab_count(world), models.size(), meshes.size(),
                                             materials.size(), images.size()));
    return CommandOutcome::proceed();
}

CommandResult assert_frame_time_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto budget = args.parse<double>(0, "milliseconds");
    if (!budget) {
        return std::unexpected(budget.error());
    }
    const auto summary = world.resource<PerfClock>().times.summary();
    if (!summary || summary->frames < engine_core::min_frames_for_assert) {
        return std::unexpected(args.failure(std::format("fewer than {} frames measured; put `wait 60` before this line",
                                                        engine_core::min_frames_for_assert)));
    }
    if (summary->average_ms < *budget) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure(std::format(
        "average frame time over the last {} frames is {:.3f} ms, budget {} ms (max {:.3f} ms); frame time depends on "
        "the machine, so raise the budget only after checking the scene did not get heavier",
        summary->frames, summary->average_ms, *budget, summary->max_ms)));
}

CommandResult assert_below(World& world, const CommandArgs& args, std::string_view what,
                           std::size_t (*actual_of)(World&)) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto limit = args.parse<std::uint64_t>(0, "count");
    if (!limit) {
        return std::unexpected(limit.error());
    }
    const std::size_t actual = actual_of(world);
    if (actual < *limit) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure(std::format("{} {}, expected fewer than {}", actual, what, *limit)));
}

CommandResult assert_entities_command(World& world, const CommandArgs& args) {
    return assert_below(world, args, "entities", [](World& in) { return in.entity_count(); });
}

CommandResult assert_visible_meshes_command(World& world, const CommandArgs& args) {
    return assert_below(world, args, "visible meshes", &visible_mesh_count);
}

}  // namespace

void install_perf(engine_api::App& app) {
    app.world().init_resource<PerfClock>();
    app.add_system(engine_api::Schedule::Last, engine_api::system_desc("perf.record_frame_time", &record_frame_time));
    engine_api::register_command(app, "perf.frame_time", "perf.frame_time", &frame_time_command);
    engine_api::register_command(app, "perf.counts", "perf.counts", &counts_command);
    engine_api::register_command(app, "perf.assets", "perf.assets", &assets_command);
    engine_api::register_command(app, "assert.frame_time_below", "assert.frame_time_below <milliseconds>",
                                 &assert_frame_time_command);
    engine_api::register_command(app, "assert.entities_below", "assert.entities_below <count>",
                                 &assert_entities_command);
    engine_api::register_command(app, "assert.visible_meshes_below", "assert.visible_meshes_below <count>",
                                 &assert_visible_meshes_command);
}

}  // namespace retreat::engine_platform
