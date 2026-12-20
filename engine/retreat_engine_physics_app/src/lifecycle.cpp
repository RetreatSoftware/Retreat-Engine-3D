// Which entities have a body: creation, deferred removal (retired.hpp), map zones.
#include <algorithm>
#include <utility>
#include <vector>

#include "internal.hpp"
#include "retreat_engine_api/intangible.hpp"
#include "retreat_engine_api/map_zones.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_physics/fnv1a.hpp"

namespace retreat::engine_physics_app {
namespace {

using engine_api::Entity;
using engine_api::FixedTime;
using engine_api::PhysicsBody;
using engine_api::PhysicsBodyKind;
using engine_api::RetiredEntity;
using engine_api::Transform;
using engine_api::World;
using engine_physics::BodyId;

// Why this entity's description was refused; it is reported once.
struct PhysicsRejected {};

[[nodiscard]] engine_physics::BodyKind to_library_kind(PhysicsBodyKind kind) {
    switch (kind) {
        case PhysicsBodyKind::Dynamic:
            return engine_physics::BodyKind::Dynamic;
        case PhysicsBodyKind::Character:
            return engine_physics::BodyKind::Character;
        case PhysicsBodyKind::Fixed:
            break;
    }
    return engine_physics::BodyKind::Fixed;
}

// The number a static body carries for its zone: only boxes of one zone cover each other's faces. 0 is no zone.
// A 32-bit hash: two zone names that collide (not expected) would share seams, the same on every machine.
[[nodiscard]] std::uint32_t zone_number(World& world, Entity entity) {
    const auto* zone = world.try_get<const engine_api::MapZone>(entity);
    if (zone == nullptr) {
        return 0;
    }
    engine_physics::Fnv1a64 hash;
    hash.text(zone->zone);
    return std::max(static_cast<std::uint32_t>(hash.value()), 1U);
}

void set_bodies(PhysicsScene& scene, std::vector<BodyEntry> bodies) {
    scene.bodies = std::make_shared<const std::vector<BodyEntry>>(std::move(bodies));
}

// Takes a static body out of the world for good, so its name can be used again.
void forget_static(World& world, engine_physics::World& physics, BodyId body) {
    if (physics.bodies().is_live(body)) {
        expect_done(world, physics.retire(body));
        expect_done(world, physics.release(body));
    }
}

void reject(World& world, Entity entity, const std::string& message) {
    world.add<PhysicsRejected>(entity);
    report_error(world, message);
}

void retire_requested(World& world) {
    std::vector<Entity> requested = world.holders_of<engine_api::RemovePhysicsBody>();
    const std::vector<Entity> net = world.holders_of<engine_api::RemoveNetEntity>();
    requested.insert(requested.end(), net.begin(), net.end());
    if (requested.empty()) {
        return;
    }
    auto& scene = world.resource<PhysicsScene>();
    std::vector<BodyEntry> bodies = *scene.bodies;
    bool removed = false;
    for (const Entity entity : requested) {
        // A replicated entity without a body is retired the same way (RemoveNetEntity).
        world.remove<engine_api::RemovePhysicsBody>(entity);
        world.remove<engine_api::RemoveNetEntity>(entity);
        if (world.has<RetiredEntity>(entity)) {
            continue;
        }
        world.add<RetiredEntity>(entity, RetiredEntity{.since_ns = world.resource<FixedTime>().elapsed_ns()});
        const auto* link = world.try_get<const PhysicsLink>(entity);
        if (link == nullptr) {
            continue;
        }
        const BodyId body = link->body;
        if (body.is_static()) {
            expect_done(world, scene.world.retire(body));
        } else {
            // A snapshot taken before brings it back.
            expect_done(world, scene.world.remove(body));
            world.remove<PhysicsLink>(entity);
            std::erase_if(bodies, [entity](const BodyEntry& entry) { return entry.entity == entity; });
            removed = true;
        }
    }
    if (removed) {
        set_bodies(scene, std::move(bodies));
    }
}

void purge_retired(World& world) {
    const auto& time = world.resource<FixedTime>();
    const engine_api::DurationNs keep =
        time.timestep_ns() * static_cast<engine_api::DurationNs>(engine_api::rollback_window_ticks + 1);
    for (const Entity entity : world.holders_of<RetiredEntity>()) {
        if (time.elapsed_ns() >= world.get<RetiredEntity>(entity).since_ns + keep) {
            static_cast<void>(world.despawn(entity));
        }
    }
}

// Writes only what differs: this runs every tick over every tagged piece.
void apply_zone_of(World& world, Entity entity) {
    const auto* zone = world.try_get<const engine_api::MapZone>(entity);
    if (zone == nullptr) {
        return;
    }
    const bool active = world.init_resource<engine_api::ActiveMapZones>().is_active(zone->zone);
    if (active == world.has<engine_api::HiddenByMapZone>(entity)) {
        if (active) {
            world.remove<engine_api::HiddenByMapZone>(entity);
        } else {
            world.add<engine_api::HiddenByMapZone>(entity);
        }
    }
    const auto* link = world.try_get<const PhysicsLink>(entity);
    if (link == nullptr || !link->body.is_static()) {
        return;
    }
    auto& physics = world.resource<PhysicsScene>().world;
    const bool disabled = (physics.bodies().static_flags(link->body) & engine_physics::static_state::disabled) != 0;
    if (active == disabled) {
        expect_done(world, physics.set_disabled(link->body, !active));
    }
    if (active == world.has<engine_api::OutOfPhysics>(entity)) {
        if (active) {
            world.remove<engine_api::OutOfPhysics>(entity);
        } else {
            world.add<engine_api::OutOfPhysics>(entity);
        }
    }
}

[[nodiscard]] bool wants_body(World& world, Entity entity) {
    return !world.has<PhysicsLink>(entity) && !world.has<RetiredEntity>(entity) && !world.has<PhysicsRejected>(entity);
}

}  // namespace

// Bodies whose entity was despawned or lost its description.
void drop_orphaned_bodies(World& world) {
    auto& scene = world.resource<PhysicsScene>();
    const auto orphaned = [&world](const BodyEntry& entry) { return !world.has<PhysicsBody>(entry.entity); };
    if (std::ranges::none_of(*scene.bodies, orphaned)) {
        return;
    }
    std::vector<BodyEntry> kept;
    kept.reserve(scene.bodies->size());
    for (const BodyEntry& entry : *scene.bodies) {
        if (!orphaned(entry)) {
            kept.push_back(entry);
            continue;
        }
        if (entry.body.is_static()) {
            forget_static(world, scene.world, entry.body);
        } else {
            expect_done(world, scene.world.remove(entry.body));
        }
        world.remove<PhysicsLink>(entry.entity);
    }
    set_bodies(scene, std::move(kept));
}

void report_error(World& world, const std::string& message) {
    engine_core::log_error(world, message);
    engine_core::fail_running_script(world, message);
}

void expect_done(World& world, const std::expected<void, engine_physics::PhysicsError>& done) {
    if (!done) {
        report_error(world, std::string("physics: ") + engine_physics::describe(done.error()));
    }
}

engine_physics::Shape to_library_shape(const engine_api::PhysicsShape& shape) {
    switch (shape.type) {
        case engine_api::PhysicsShapeType::Cuboid:
            return engine_physics::Shape::cuboid(shape.half_extents);
        case engine_api::PhysicsShapeType::Ball:
            return engine_physics::Shape::ball(shape.radius);
        case engine_api::PhysicsShapeType::Capsule:
            break;
    }
    return engine_physics::Shape::capsule(shape.half_height, shape.radius);
}

void create_pending_bodies(World& world) {
    // Most ticks nothing wants a body: find that out with one unordered pass over the holders (a walk in name order
    // over every body cost 39 ms of an 80 ms debug tick with 2000 fixed bodies), and only sort what is pending.
    std::vector<Entity> pending;
    for (const Entity entity : world.holders_of<PhysicsBody>()) {
        if (!wants_body(world, entity)) {
            continue;
        }
        if (!world.name_of(entity).has_value()) {
            reject(world, entity,
                   "an entity has a PhysicsBody but no Name; physics bodies need a unique Name, which sets their "
                   "deterministic order");
            continue;
        }
        pending.push_back(entity);
    }
    // Bodies are made in the byte order of their names (the order the name-ordered walk used), never in the order the
    // entities were added.
    std::ranges::stable_sort(
        pending, [&world](Entity left, Entity right) { return *world.name_of(left) < *world.name_of(right); });
    if (pending.empty()) {
        return;
    }
    auto& scene = world.resource<PhysicsScene>();
    std::vector<BodyEntry> bodies = *scene.bodies;
    bodies.reserve(bodies.size() + pending.size());
    for (const Entity entity : pending) {
        const std::string name(*world.name_of(entity));
        if (!world.parent_of(entity).is_null()) {
            reject(world, entity,
                   "`" + name +
                       "` has a PhysicsBody and a parent; physics bodies must be root entities (their Transform is "
                       "their world pose)");
            continue;
        }
        if (!world.has<Transform>(entity)) {
            world.add<Transform>(entity);
        }
        const PhysicsBody body = world.get<PhysicsBody>(entity);
        const Transform transform = world.get<Transform>(entity);
        const auto added = scene.world.add({.key = engine_physics::BodyKey(name),
                                            .kind = to_library_kind(body.kind),
                                            .shape = to_library_shape(body.shape),
                                            .shape_offset = body.shape_offset,
                                            .position = transform.translation,
                                            .rotation = transform.rotation,
                                            .zone = zone_number(world, entity)});
        if (!added) {
            reject(world, entity, "`" + name + "`: " + engine_physics::describe(added.error()));
            continue;
        }
        bodies.push_back({.entity = entity, .body = *added});
        world.add<PhysicsLink>(entity, PhysicsLink{.body = *added});
        if (body.kind != PhysicsBodyKind::Fixed && !world.has<engine_api::PhysicsVelocity>(entity)) {
            world.add<engine_api::PhysicsVelocity>(entity);
        }
        if (!world.has<engine_api::Replicated>(entity)) {
            world.add<engine_api::Replicated>(entity);
        }
        if (world.has<engine_api::Intangible>(entity)) {
            expect_done(world, scene.world.set_intangible(*added, true));
        }
        // A body made outside a tick (server state) must not wait for the next zone pass.
        apply_zone_of(world, entity);
    }
    set_bodies(scene, std::move(bodies));
}

void run_lifecycle(World& world) {
    retire_requested(world);
    purge_retired(world);
    drop_orphaned_bodies(world);
    create_pending_bodies(world);
}

void apply_map_zones(World& world) {
    // Each switch wakes only what touches that body, so the order does not matter.
    for (const Entity entity : world.holders_of<engine_api::MapZone>()) {
        apply_zone_of(world, entity);
    }
}

}  // namespace retreat::engine_physics_app
