// The contract's `cast_ray` / `cast_shape` / `cast_arc` over the app's physics world.
#include <algorithm>
#include <optional>
#include <vector>

#include "internal.hpp"
#include "retreat_engine_physics/query.hpp"

namespace retreat::engine_physics_app {
namespace {

using engine_api::CastHit;
using engine_api::Entity;
using engine_api::World;

}  // namespace

std::vector<engine_physics::BodyId> excluded_bodies(World& world, const std::vector<Entity>& entities) {
    std::vector<engine_physics::BodyId> ids;
    for (const Entity entity : entities) {
        if (const auto* link = world.try_get<const PhysicsLink>(entity)) {
            ids.push_back(link->body);
        }
    }
    return ids;
}

CastHit to_contract(World& world, const engine_physics::CastHit& hit) {
    // By body, not by name: names need not be unique.
    Entity entity{};
    for (const BodyEntry& entry : *world.resource<PhysicsScene>().bodies) {
        if (hit.id == entry.body) {
            entity = entry.entity;
            break;
        }
    }
    return {
        .entity = entity, .name = hit.key.text(), .distance = hit.distance, .point = hit.point, .normal = hit.normal};
}

namespace {

std::optional<CastHit> ray(World& world, const engine_api::RayCast& cast) {
    const auto ids = excluded_bodies(world, cast.exclude);
    const auto hit = engine_physics::cast_ray(
        world.resource<PhysicsScene>().world.bodies(),
        {.origin = cast.origin, .direction = cast.direction, .max_distance = cast.max_distance}, {.exclude = ids});
    return hit ? std::optional<CastHit>(to_contract(world, *hit)) : std::nullopt;
}

std::optional<CastHit> shape(World& world, const engine_api::ShapeCast& cast) {
    if (!cast.shape.is_valid()) {
        return std::nullopt;
    }
    const auto ids = excluded_bodies(world, cast.exclude);
    const auto hit = engine_physics::cast_shape(world.resource<PhysicsScene>().world.bodies(),
                                                {.shape = to_library_shape(cast.shape),
                                                 .origin = cast.origin,
                                                 .rotation = cast.rotation,
                                                 .direction = cast.direction,
                                                 .max_distance = cast.max_distance},
                                                {.exclude = ids});
    return hit ? std::optional<CastHit>(to_contract(world, *hit)) : std::nullopt;
}

std::vector<CastHit> arc(World& world, const engine_api::ArcCast& cast) {
    const auto ids = excluded_bodies(world, cast.exclude);
    std::vector<CastHit> hits;
    for (const engine_physics::CastHit& hit : engine_physics::cast_arc(world.resource<PhysicsScene>().world.bodies(),
                                                                       {.origin = cast.origin,
                                                                        .forward = cast.forward,
                                                                        .up = cast.up,
                                                                        .arc_degrees = cast.arc_degrees,
                                                                        .reach = cast.reach,
                                                                        .radius = cast.radius,
                                                                        .rays = cast.rays},
                                                                       {.exclude = ids})) {
        hits.push_back(to_contract(world, hit));
    }
    return hits;
}

}  // namespace

engine_api::PhysicsCaster physics_caster() {
    return {.ray = &ray, .shape = &shape, .arc = &arc};
}

}  // namespace retreat::engine_physics_app
