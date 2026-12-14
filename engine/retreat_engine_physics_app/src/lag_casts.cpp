// The contract's lag-compensated casts: fixed bodies where they are, moving bodies from PoseHistory.
#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"
#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_api/intangible.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_physics/query.hpp"

namespace retreat::engine_physics_app {
namespace {

using coresdk_math::Vec3;
using engine_api::CastHit;
using engine_api::Entity;
using engine_api::World;
using engine_physics::PastScene;
using engine_physics::PastTarget;

// The past targets of one cast and whose they are (`entities[i]` belongs to `targets[i]`).
struct Rewound {
    std::vector<PastTarget> targets;
    std::vector<Entity> entities;
};

// The entity each of `names` belongs to: the live moving body of that name, else the oldest retired one (a retired
// entity stays for the rollback window, well past the rewind: the shooter saw it).
[[nodiscard]] std::map<std::string, Entity, std::less<>> past_entities(World& world, const HeldNames& names) {
    std::map<std::string, Entity, std::less<>> entities;
    for (const BodyEntry& entry : *world.resource<PhysicsScene>().bodies) {
        const auto name = world.name_of(entry.entity);
        if (!entry.body.is_static() && name.has_value() && names.contains(*name)) {
            entities.emplace(*name, entry.entity);
        }
    }
    std::map<std::string, std::pair<engine_api::DurationNs, Entity>, std::less<>> retired;
    for (const Entity entity : world.holders_of<engine_api::RetiredEntity>()) {
        const auto name = world.name_of(entity);
        const auto* body = world.try_get<const engine_api::PhysicsBody>(entity);
        if (!name.has_value() || body == nullptr || body->kind == engine_api::PhysicsBodyKind::Fixed ||
            !names.contains(*name)) {
            continue;
        }
        const auto since = world.get<const engine_api::RetiredEntity>(entity).since_ns;
        const auto [found, added] = retired.try_emplace(std::string(*name), since, entity);
        if (!added && since < found->second.first) {
            found->second = {since, entity};
        }
    }
    for (const auto& [name, one] : retired) {
        entities.try_emplace(name, one.second);
    }
    return entities;
}

// The past bodies that may reach `box`: not the excluded, the bodyless or those intangible now (judged now, like
// health).
[[nodiscard]] Rewound rewind(World& world, const std::vector<Entity>& exclude, const engine_physics::Aabb& box,
                             double view_tick) {
    const auto may_reach = [&box](Vec3 center, float reach) {
        const Vec3 r{reach, reach, reach};
        return engine_physics::overlaps({center - r, center + r}, box);
    };
    const auto near = world.resource<PoseHistory>().near(view_tick, may_reach);
    HeldNames names;
    for (const auto& [name, body] : near) {
        names.insert(name);
    }
    const auto entities = past_entities(world, names);
    Rewound rewound;
    for (const auto& [name, body] : near) {
        const auto entity = entities.find(name);
        if (!body.description.has_value() || entity == entities.end() ||
            std::ranges::find(exclude, entity->second) != exclude.end() ||
            world.has<engine_api::Intangible>(entity->second)) {
            continue;
        }
        rewound.targets.push_back(
            {.key = engine_physics::BodyKey(name),
             .shape = to_library_shape(body.description->shape),
             .center = body.translation + coresdk_math::rotate(body.rotation, body.description->shape_offset),
             .rotation = body.rotation});
        rewound.entities.push_back(entity->second);
    }
    return rewound;
}

[[nodiscard]] bool has_history(World& world, double view_tick) {
    return view_tick > 0.0 && world.resource<PoseHistory>().newest().has_value();
}

// Casts against the past: `box` bounds the cast, `run` is the library cast.
template <class Run>
[[nodiscard]] std::optional<CastHit> cast_past(World& world, const std::vector<Entity>& exclude,
                                               const std::optional<engine_physics::Aabb>& box, double view_tick,
                                               const Run& run) {
    if (!box.has_value()) {
        return std::nullopt;
    }
    const Rewound rewound = rewind(world, exclude, *box, view_tick);
    const PoseHistory& history = world.resource<PoseHistory>();
    // A fixed body whose name the history holds at that time is that past body instead.
    const PastScene past{.targets = rewound.targets, .replaces_static = [&](const engine_physics::BodyKey& key) {
                             return history.is_at(key.text(), view_tick);
                         }};
    const auto ids = excluded_bodies(world, exclude);
    const std::optional<engine_physics::CastHit> hit =
        run(world.resource<PhysicsScene>().world.bodies(), engine_physics::QueryFilter{.exclude = ids}, past);
    if (!hit.has_value()) {
        return std::nullopt;
    }
    if (!hit->past.has_value()) {
        return to_contract(world, *hit);
    }
    return CastHit{.entity = rewound.entities[*hit->past],
                   .name = hit->key.text(),
                   .distance = hit->distance,
                   .point = hit->point,
                   .normal = hit->normal};
}

std::optional<CastHit> ray_at(World& world, const engine_api::RayCast& cast, double view_tick) {
    if (!has_history(world, view_tick)) {
        return engine_api::cast_ray(world, cast);
    }
    const engine_physics::RayCast library{
        .origin = cast.origin, .direction = cast.direction, .max_distance = cast.max_distance};
    return cast_past(world, cast.exclude, engine_physics::swept_box(library), view_tick,
                     [&](const auto& store, const auto& filter, const PastScene& past) {
                         return engine_physics::cast_ray(store, library, filter, &past);
                     });
}

std::optional<CastHit> shape_at(World& world, const engine_api::ShapeCast& cast, double view_tick) {
    if (!has_history(world, view_tick)) {
        return engine_api::cast_shape(world, cast);
    }
    if (!cast.shape.is_valid()) {
        return std::nullopt;
    }
    const engine_physics::ShapeCast library{.shape = to_library_shape(cast.shape),
                                            .origin = cast.origin,
                                            .rotation = cast.rotation,
                                            .direction = cast.direction,
                                            .max_distance = cast.max_distance};
    return cast_past(world, cast.exclude, engine_physics::swept_box(library), view_tick,
                     [&](const auto& store, const auto& filter, const PastScene& past) {
                         return engine_physics::cast_shape(store, library, filter, &past);
                     });
}

std::vector<CastHit> arc_at(World& world, const engine_api::ArcCast& cast, double view_tick) {
    std::vector<CastHit> hits;
    for (const Vec3 direction : engine_physics::arc_directions(cast.forward, cast.up, cast.arc_degrees, cast.rays)) {
        auto hit = shape_at(world,
                            {.shape = engine_api::PhysicsShape::ball(cast.radius),
                             .origin = cast.origin,
                             .direction = direction,
                             .max_distance = cast.reach,
                             .exclude = cast.exclude},
                            view_tick);
        if (!hit.has_value()) {
            continue;
        }
        const auto known = std::ranges::lower_bound(hits, hit->name, {}, &CastHit::name);
        if (known == hits.end() || known->name != hit->name) {
            hits.insert(known, *std::move(hit));
        } else if (hit->distance < known->distance) {
            *known = *std::move(hit);
        }
    }
    return hits;
}

}  // namespace

engine_api::LagCaster lag_caster() {
    return {.ray = &ray_at, .shape = &shape_at, .arc = &arc_at};
}

}  // namespace retreat::engine_physics_app
