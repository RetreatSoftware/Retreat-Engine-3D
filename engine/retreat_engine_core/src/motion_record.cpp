#include "retreat_engine_core/motion_record.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/game_camera.hpp"
#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/launch_options.hpp"
#include "retreat_engine_core/platform_traits.hpp"

namespace retreat::engine_core {

namespace {

namespace api = engine_api;
using coresdk_math::Vec3;

// The walk is judged between the points this far (units) from where it starts and ends, so that starting and
// stopping do not count.
constexpr float trim_distance = 0.4F;
constexpr std::size_t min_judged_frames = 8;

struct Recording {
    api::Entity entity{};
    std::size_t frames = 0;
    std::vector<MotionSample> samples;
};

// Recordings in progress and finished ones, by label.
struct MotionRecordings {  // NOLINT(bugprone-exception-escape): MSVC's std::map move allocates its head node
    std::map<std::string, Recording> running;
    std::map<std::string, std::vector<MotionSample>> finished;
    // Frames seen, for the deterministic clock.
    std::uint64_t frames = 0;
};

std::string describe(const MotionStats& stats) {
    return std::format(
        "{} frames at {:.1f} fps, speed {:.3f}, rms error {:.3f} ms, max error {:.3f} ms, {} uneven, {} backward",
        stats.frames, stats.frames_per_second, stats.speed, stats.rms_error_ms, stats.max_error_ms, stats.uneven_frames,
        stats.backward_frames);
}

[[maybe_unused]] void write_csv(api::World& world, const std::string& label, const std::vector<MotionSample>& samples) {
    std::string text = "time,x,y,z,camera_x,camera_y,camera_z,forward_x,forward_y,forward_z,view_tick,overstep,yaw\n";
    for (const MotionSample& sample : samples) {
        const auto& [at, camera, forward] = std::tie(sample.position, sample.camera, sample.forward);
        text +=
            std::format("{},{},{},{},{},{},{},{},{},{},{},{},{}\n", sample.time, at.x, at.y, at.z, camera.x, camera.y,
                        camera.z, forward.x, forward.y, forward.z, sample.view_tick, sample.overstep, sample.yaw);
    }
    std::error_code error;
    std::filesystem::create_directories("target/motion", error);
    std::ofstream file("target/motion/" + label + ".csv", std::ios::binary);
    file << text;
    if (!file) {
        log_error(world, "motion " + label + ": cannot write target/motion/" + label + ".csv");
    }
}

double frame_seconds(api::World& world, MotionRecordings& recordings) {
    const auto* options = world.try_resource<const LaunchOptions>();
    // A script without --real-time runs one fixed tick per frame.
    if (options != nullptr && options->commands_file && !options->real_time) {
        return static_cast<double>(recordings.frames) *
               static_cast<double>(world.resource<const api::FixedTime>().timestep_ns()) * 1e-9;
    }
    return static_cast<double>(world.resource<const api::RealTime>().elapsed_ns()) * 1e-9;
}

void record_frames(api::World& world) {
    auto& recordings = world.resource<MotionRecordings>();
    ++recordings.frames;
    if (recordings.running.empty()) {
        return;
    }
    Vec3 camera{};
    Vec3 forward{};
    if (const api::ActiveCamera active = api::active_camera(world); active.camera != nullptr) {
        camera = active.camera->position;
        forward = coresdk_math::normalize_or(active.camera->target - active.camera->position, {});
    }
    const auto* view = world.try_resource<const api::NetViewTick>();
    std::vector<std::string> done;
    for (auto& [label, recording] : recordings.running) {
        const auto* drawn =
            world.is_alive(recording.entity) ? world.try_get<api::GlobalTransform>(recording.entity) : nullptr;
        if (drawn != nullptr) {
            // Where -Z points once drawn: the third column of the linear part, negated.
            const float front_x = -drawn->linear.row0.z;
            const float front_z = -drawn->linear.row2.z;
            recording.samples.push_back({.time = frame_seconds(world, recordings),
                                         .position = drawn->translation,
                                         .camera = camera,
                                         .forward = forward,
                                         .view_tick = view != nullptr && view->view ? *view->view : 0.0,
                                         .overstep = world.resource<const api::FixedTime>().overstep_fraction(),
                                         .yaw = std::atan2(-front_x, -front_z)});
        }
        if (recording.samples.size() >= recording.frames || drawn == nullptr) {
            done.push_back(label);
        }
    }
    for (const std::string& label : done) {
        auto node = recordings.running.extract(label);
        std::vector<MotionSample> samples = std::move(node.mapped().samples);
        const auto stats = motion_stats(samples);
        log_info(world,
                 "motion " + label + ": " +
                     (stats ? describe(*stats) : std::format("{} frames, the entity barely moved", samples.size())));
        if constexpr (!platform_is_web) {
            write_csv(world, label, samples);
        }
        recordings.finished.insert_or_assign(label, std::move(samples));
    }
}

api::CommandResult record_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    const auto label = args.parse<std::string>(1, "label");
    const auto frames = args.parse<std::uint32_t>(2, "frames");
    if (!name) {
        return std::unexpected(name.error());
    }
    if (!label) {
        return std::unexpected(label.error());
    }
    if (!frames) {
        return std::unexpected(frames.error());
    }
    if (!std::ranges::all_of(*label, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        })) {
        return std::unexpected(args.failure("the label is a file name: letters, digits, `_` and `-`"));
    }
    const auto entity = api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    auto& recordings = world.resource<MotionRecordings>();
    recordings.finished.erase(*label);
    recordings.running.insert_or_assign(*label, Recording{.entity = *entity, .frames = *frames, .samples = {}});
    return api::CommandOutcome::proceed();
}

api::CommandResult assert_recorded(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto label = args.parse<std::string>(0, "label");
    if (!label) {
        return std::unexpected(label.error());
    }
    if (!world.resource<const MotionRecordings>().finished.contains(*label)) {
        return std::unexpected(args.failure("`" + *label + "` is not recorded yet"));
    }
    return api::CommandOutcome::proceed();
}

api::CommandResult assert_even(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto label = args.parse<std::string>(0, "label");
    const auto max_error_ms = args.parse<double>(1, "max_error_ms");
    if (!label) {
        return std::unexpected(label.error());
    }
    if (!max_error_ms) {
        return std::unexpected(max_error_ms.error());
    }
    const auto& finished = world.resource<const MotionRecordings>().finished;
    const auto found = finished.find(*label);
    if (found == finished.end()) {
        return std::unexpected(args.failure("`" + *label + "` is not recorded"));
    }
    const auto stats = motion_stats(found->second);
    if (!stats) {
        return std::unexpected(args.failure("`" + *label + "` barely moved"));
    }
    if (!(stats->max_error_ms <= *max_error_ms)) {
        return std::unexpected(args.failure("`" + *label + "` moved unevenly: " + describe(*stats)));
    }
    return api::CommandOutcome::proceed();
}

}  // namespace

std::optional<MotionStats> motion_stats(std::span<const MotionSample> samples) {
    if (samples.empty()) {
        return std::nullopt;
    }
    const Vec3 first = samples.front().position;
    const Vec3 last = samples.back().position;
    std::size_t from = 0;
    while (from < samples.size() && !(coresdk_math::length(samples[from].position - first) > trim_distance)) {
        ++from;
    }
    std::size_t end = samples.size();
    while (end > 0 && !(coresdk_math::length(samples[end - 1].position - last) > trim_distance)) {
        --end;
    }
    if (from >= end || end - from < min_judged_frames) {
        return std::nullopt;
    }
    const auto walk = samples.subspan(from, end - from);
    const Vec3 across = walk.back().position - walk.front().position;
    if (!(coresdk_math::length(across) > 0.0F)) {
        return std::nullopt;
    }
    const Vec3 direction = coresdk_math::normalize_or(across, {});
    std::vector<std::pair<double, double>> points;
    points.reserve(walk.size());
    for (const MotionSample& sample : walk) {
        points.emplace_back(sample.time - walk.front().time,
                            static_cast<double>(coresdk_math::dot(sample.position - walk.front().position, direction)));
    }
    const auto count = static_cast<double>(points.size());
    double mean_time = 0.0;
    double mean_along = 0.0;
    for (const auto& [time, along] : points) {
        mean_time += time;
        mean_along += along;
    }
    mean_time /= count;
    mean_along /= count;
    double spread = 0.0;
    double product = 0.0;
    for (const auto& [time, along] : points) {
        spread += (time - mean_time) * (time - mean_time);
        product += (time - mean_time) * (along - mean_along);
    }
    const double speed = product / spread;
    if (!(std::isfinite(speed) && speed > 0.0)) {
        return std::nullopt;
    }
    MotionStats stats{
        .frames = points.size(), .frames_per_second = (count - 1.0) / points.back().first, .speed = speed};
    double squares = 0.0;
    for (const auto& [time, along] : points) {
        const double error = (along - mean_along - speed * (time - mean_time)) / speed * 1000.0;
        squares += error * error;
        stats.max_error_ms = std::max(stats.max_error_ms, std::abs(error));
    }
    stats.rms_error_ms = std::sqrt(squares / count);
    for (std::size_t i = 1; i < points.size(); ++i) {
        const double step =
            (points[i].second - points[i - 1].second) / std::max(points[i].first - points[i - 1].first, 1.0e-6) / speed;
        stats.uneven_frames += step < 0.5 || step > 1.5 ? 1U : 0U;
        stats.backward_frames += step < -0.01 ? 1U : 0U;
    }
    return stats;
}

void install_motion_record(api::App& app) {
    app.insert_resource(MotionRecordings{});
    // After transform propagation: GlobalTransform is what is drawn.
    app.add_system(api::Schedule::Last, api::system_desc("motion.record_frames", &record_frames));
    api::register_command(app, "motion.record", "motion.record <name> <label> <frames>", &record_command);
    api::register_command(app, "assert.motion_recorded", "assert.motion_recorded <label>", &assert_recorded);
    api::register_command(app, "assert.motion_even", "assert.motion_even <label> <max_error_ms>", &assert_even);
}

}  // namespace retreat::engine_core
