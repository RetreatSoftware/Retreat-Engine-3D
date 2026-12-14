// Where entities are drawn, without touching the simulation (Rust: render_smoothing.rs):
//  - `render.remember_pose` (FixedFirst) keeps the pose before the tick;
//  - a client's correction reports how far it moved the entity (poses_before_correction, absorb_correction); that
//    jump becomes an offset that fades out;
//  - `render.decide_poses` (Update, set `render.drawn_poses`) decides the pose to draw: the server's past for
//    remote-interpolated entities (DrawnPast), else between the two ticks plus the offset;
//  - in PostUpdate, just for transform propagation, `Transform` holds the pose to draw; right after, the simulation
//    pose is put back. So GlobalTransform is smooth and every simulation system reads the true Transform.
// Under a command script the clock has no overstep, so the picture is exactly one tick behind.
#include "retreat_engine_api/render_smoothing.hpp"

#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/number_text.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/view_install.hpp"

namespace retreat::engine_core {

using coresdk_math::Quat;
using coresdk_math::Vec3;
using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::DrawnPose;
using engine_api::Entity;
using engine_api::RenderSmoothing;
using engine_api::Transform;
using engine_api::World;

namespace {

// What the engine keeps for a drawn entity.
struct SmoothingState {
    std::optional<Transform> previous{};
    // Added to the drawn position; fades out.
    Vec3 offset{};
    // The pose to draw this frame.
    std::optional<Transform> drawn{};
    // The simulation pose, while Transform holds the drawn one.
    std::optional<Transform> simulation{};
};

Quat slerp(Quat from, Quat to, float fraction) {
    float cosine = (from.x * to.x) + (from.y * to.y) + (from.z * to.z) + (from.w * to.w);
    // The short way round.
    if (cosine < 0.0F) {
        to = {-to.x, -to.y, -to.z, -to.w};
        cosine = -cosine;
    }
    float a = 1.0F - fraction;
    float b = fraction;
    if (cosine < 0.9995F) {
        const float angle = std::acos(cosine);
        const float sine = std::sin(angle);
        a = std::sin((1.0F - fraction) * angle) / sine;
        b = std::sin(fraction * angle) / sine;
    }
    return coresdk_math::normalize(
        {(from.x * a) + (to.x * b), (from.y * a) + (to.y * b), (from.z * a) + (to.z * b), (from.w * a) + (to.w * b)});
}

void remember_pose(World& world) {
    world.for_each_unordered<const DrawnPose, const Transform>(
        [&](Entity entity, const DrawnPose&, const Transform& transform) {
            if (auto* state = world.try_get<SmoothingState>(entity)) {
                state->previous = transform;
            } else {
                world.add<SmoothingState>(entity, SmoothingState{.previous = transform});
            }
        });
}

void decide_poses(World& world) {
    // Virtual time, not the wall clock: under a script a frame is one tick, so a fade looks the same on any machine.
    const auto seconds =
        static_cast<float>(static_cast<double>(world.resource<const engine_api::VirtualTime>().delta_ns()) * 1.0e-9);
    const float fraction = world.resource<const engine_api::FixedTime>().overstep_fraction();
    if (const auto fill = world.resource<engine_api::DrawnPast>().fill; fill != nullptr) {
        fill(world);
    }
    const auto& past = world.resource<const engine_api::DrawnPast>();
    // Added and removed after the walk: changing components would move what it walks.
    std::vector<std::pair<Entity, bool>> hidden_by_past;
    world.for_each_unordered<DrawnPose, const Transform>(
        [&](Entity entity, DrawnPose& pose, const Transform& transform) {
            Transform drawn = transform;
            const DrawnPose* server = nullptr;
            const auto* remote = world.try_get<const engine_api::RemoteInterpolation>(entity);
            if (const auto name = world.name_of(entity); name && remote != nullptr && remote->enabled) {
                if (const auto found = past.bodies.find(*name); found != past.bodies.end()) {
                    server = &found->second;
                }
            }
            const bool from_past = remote != nullptr && remote->enabled && world.has<engine_api::NetPose>(entity) &&
                                   !world.has<engine_api::PhysicsBody>(entity);
            if (from_past && past.recorded) {
                hidden_by_past.emplace_back(entity, server == nullptr);
            } else if (!from_past && world.has<engine_api::HiddenByPast>(entity)) {
                hidden_by_past.emplace_back(entity, false);
            }
            if (auto* state = world.try_get<SmoothingState>(entity)) {
                if (server != nullptr) {
                    drawn.translation = server->translation;
                    drawn.rotation = server->rotation;
                    state->offset = {};
                } else if (const auto* settings = world.try_get<const RenderSmoothing>(entity)) {
                    state->offset = faded(state->offset, seconds, settings->half_life);
                    Transform previous = state->previous.value_or(drawn);
                    // A teleport is not walked through.
                    if (coresdk_math::length(previous.translation - drawn.translation) > settings->snap_distance) {
                        previous = drawn;
                    }
                    drawn = between(previous, drawn, fraction);
                    drawn.translation += state->offset;
                }
                state->drawn = drawn;
            }
            pose = {.translation = drawn.translation, .rotation = drawn.rotation};
        });
    for (const auto& [entity, hidden] : hidden_by_past) {
        if (hidden) {
            world.add<engine_api::HiddenByPast>(entity);
        } else {
            world.remove<engine_api::HiddenByPast>(entity);
        }
    }
}

void draw_smoothed_poses(World& world) {
    world.for_each_unordered<SmoothingState, Transform>([](Entity, SmoothingState& state, Transform& transform) {
        if (state.drawn) {
            state.simulation = transform;
            transform = *state.drawn;
            state.drawn.reset();
        }
    });
}

void restore_simulation_poses(World& world) {
    world.for_each_unordered<SmoothingState, Transform>([](Entity, SmoothingState& state, Transform& transform) {
        if (state.simulation) {
            transform = *state.simulation;
            state.simulation.reset();
        }
    });
}

CommandResult smooth_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto half_life = args.parse<float>(1, "half_life");
    const auto snap = args.parse<float>(2, "snap_distance");
    for (const auto* value : {&half_life, &snap}) {
        if (!*value) {
            return std::unexpected(value->error());
        }
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    world.add<RenderSmoothing>(*entity, RenderSmoothing{.half_life = *half_life, .snap_distance = *snap});
    if (!world.has<DrawnPose>(*entity)) {
        world.add<DrawnPose>(*entity);
    }
    return CommandOutcome::proceed();
}

std::string point_text(Vec3 v) {
    return "[" + engine_api::display_number(v.x) + ", " + engine_api::display_number(v.y) + ", " +
           engine_api::display_number(v.z) + "]";
}

CommandResult assert_drawn_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(5); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto x = args.parse<float>(1, "x");
    const auto y = args.parse<float>(2, "y");
    const auto z = args.parse<float>(3, "z");
    const auto tolerance = args.parse<float>(4, "tolerance");
    for (const auto* value : {&x, &y, &z, &tolerance}) {
        if (!*value) {
            return std::unexpected(value->error());
        }
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    const auto* drawn = world.try_get<const engine_api::GlobalTransform>(*entity);
    if (drawn == nullptr) {
        return std::unexpected(args.failure("`" + *name + "` has no transform"));
    }
    const Vec3 at = drawn->translation;
    if (coresdk_math::length(at - Vec3{*x, *y, *z}) <= *tolerance) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("`" + *name + "` is drawn at " + point_text(at) + ", expected " +
                                        point_text({*x, *y, *z}) + " within " +
                                        engine_api::display_number(*tolerance)));
}

}  // namespace

Vec3 faded(Vec3 offset, float seconds, float half_life) {
    if (!(half_life > 0.0F)) {
        return {};
    }
    return offset * std::pow(0.5F, seconds / half_life);
}

Vec3 absorbed(Vec3 offset, Vec3 jump, float snap_distance) {
    if (coresdk_math::length(jump) > snap_distance) {
        return {};
    }
    return offset - jump;
}

Transform between(const Transform& previous, const Transform& current, float fraction) {
    return {.translation = coresdk_math::lerp(previous.translation, current.translation, fraction),
            .rotation = slerp(previous.rotation, current.rotation, fraction),
            .scale = current.scale};
}

std::map<std::string, Vec3> poses_before_correction(World& world) {
    std::map<std::string, Vec3> before;
    world.for_each_unordered<const RenderSmoothing, const Transform>(
        [&](Entity entity, const RenderSmoothing&, const Transform& transform) {
            if (const auto name = world.name_of(entity)) {
                before.emplace(std::string(*name), transform.translation);
            }
        });
    return before;
}

void absorb_correction(World& world, const std::map<std::string, Vec3>& before) {
    world.for_each_unordered<const RenderSmoothing, const Transform>(
        [&](Entity entity, const RenderSmoothing& settings, const Transform& transform) {
            const auto name = world.name_of(entity);
            auto* state = world.try_get<SmoothingState>(entity);
            if (!name || state == nullptr) {
                return;
            }
            if (const auto old = before.find(std::string(*name)); old != before.end()) {
                state->offset = absorbed(state->offset, transform.translation - old->second, settings.snap_distance);
            }
        });
}

void install_render_smoothing(engine_api::App& app) {
    app.world().init_resource<engine_api::DrawnPast>();
    app.add_system(engine_api::Schedule::FixedFirst, engine_api::system_desc("render.remember_pose", &remember_pose));
    app.declare_set(engine_api::Schedule::Update,
                    engine_api::set_desc(std::string(engine_api::drawn_pose_systems_set)));
    app.add_system(engine_api::Schedule::Update,
                   engine_api::system_desc("render.decide_poses", &decide_poses, {}, {},
                                           {std::string(engine_api::drawn_pose_systems_set)}));
    app.add_system(engine_api::Schedule::PostUpdate,
                   engine_api::system_desc("render.draw_smoothed", &draw_smoothed_poses, {},
                                           {std::string(engine_api::transform_propagate_set)}, {}));
    app.add_system(engine_api::Schedule::PostUpdate,
                   engine_api::system_desc("render.restore_poses", &restore_simulation_poses,
                                           {std::string(engine_api::transform_propagate_set)}, {}, {}));
    engine_api::register_command(app, "render.smooth", "render.smooth <name> <half_life> <snap_distance>",
                                 &smooth_command);
    engine_api::register_command(app, "assert.drawn_position", "assert.drawn_position <name> <x> <y> <z> <tolerance>",
                                 &assert_drawn_command);
}

}  // namespace retreat::engine_core
