#include "retreat_engine_physics_app/snapshot.hpp"

#include <algorithm>
#include <utility>

#include "internal.hpp"
#include "retreat_engine_api/map_zones.hpp"
#include "retreat_engine_api/retired.hpp"

namespace retreat::engine_physics_app {
namespace {

using engine_api::Entity;
using engine_api::FixedTime;
using engine_api::PhysicsBody;
using engine_api::World;

[[nodiscard]] std::string name_in(const engine_physics::World& physics, engine_physics::BodyId body) {
    return body.is_static() ? physics.bodies().static_body(body).key.text() : physics.bodies().moving(body).key.text();
}

[[nodiscard]] bool retired_static(const PhysicsSnapshot& snapshot, engine_physics::BodyId body) {
    return body.is_static() &&
           (snapshot.world.bodies().static_flags(body) & engine_physics::static_state::retired) != 0;
}

[[nodiscard]] std::optional<RollbackError> missing_bodies(World& world, const PhysicsSnapshot& snapshot) {
    std::vector<std::string> names;
    for (const BodyEntry& entry : *snapshot.bodies) {
        const bool gone = !world.is_alive(entry.entity) || !world.has<PhysicsBody>(entry.entity);
        if (gone && !retired_static(snapshot, entry.body)) {
            names.push_back(name_in(snapshot.world, entry.body));
        }
    }
    if (names.empty()) {
        return std::nullopt;
    }
    std::ranges::sort(names);
    std::string list;
    for (const std::string& name : names) {
        list += (list.empty() ? "`" : ", `") + name + "`";
    }
    return RollbackError{.despawned = std::move(names),
                         .message = "physics bodies " + list +
                                    " were despawned (or lost their "
                                    "PhysicsBody) after the snapshot was captured and cannot be brought back; "
                                    "delay despawning bodies until the rollback window has passed"};
}

}  // namespace

PhysicsSnapshot capture_physics(World& world) {
    const auto& scene = world.resource<PhysicsScene>();
    std::vector<Entity> described = world.holders_of<PhysicsBody>();
    std::vector<PendingPose> pending;
    for (const Entity entity : described) {
        if (world.has<PhysicsLink>(entity) || world.has<engine_api::RetiredEntity>(entity) ||
            !world.has<engine_api::Transform>(entity)) {
            continue;
        }
        const auto* velocity = world.try_get<const engine_api::PhysicsVelocity>(entity);
        pending.push_back({.entity = entity,
                           .transform = world.get<engine_api::Transform>(entity),
                           .velocity = velocity == nullptr ? std::nullopt : std::optional(*velocity)});
    }
    return {.world = scene.world,
            .bodies = scene.bodies,
            .described = std::move(described),
            .pending = std::move(pending),
            .rng = world.resource<engine_api::SimulationRng>(),
            .tick = world.resource<FixedTime>().tick(),
            .components = engine_api::capture_rollback_components(world)};
}

std::expected<void, RollbackError> restore_physics(World& world, const PhysicsSnapshot& snapshot) {
    if (auto refused = missing_bodies(world, snapshot)) {
        return std::unexpected(std::move(*refused));
    }
    // Entities that got a body description since: spawned after the capture.
    std::vector<std::uint32_t> known;
    known.reserve(snapshot.described.size());
    for (const Entity entity : snapshot.described) {
        known.push_back(entity.bits);
    }
    std::ranges::sort(known);
    for (const Entity entity : world.holders_of<PhysicsBody>()) {
        if (!std::ranges::binary_search(known, entity.bits)) {
            static_cast<void>(world.despawn(entity));
        }
    }
    auto& scene = world.resource<PhysicsScene>();
    scene.world = snapshot.world;
    scene.bodies = snapshot.bodies;
    // Retired pieces purged since the capture are gone for good.
    if (std::ranges::any_of(*snapshot.bodies,
                            [&world](const BodyEntry& entry) { return !world.is_alive(entry.entity); })) {
        std::vector<BodyEntry> alive;
        for (const BodyEntry& entry : *snapshot.bodies) {
            if (world.is_alive(entry.entity)) {
                alive.push_back(entry);
            } else {
                expect_done(world, scene.world.release(entry.body));
            }
        }
        scene.bodies = std::make_shared<const std::vector<BodyEntry>>(std::move(alive));
    }
    for (const Entity entity : world.holders_of<PhysicsLink>()) {
        world.remove<PhysicsLink>(entity);
    }
    for (const BodyEntry& entry : *scene.bodies) {
        world.add<PhysicsLink>(entry.entity, PhysicsLink{.body = entry.body});
    }
    engine_api::restore_rollback_components(world, snapshot.components);
    for (const PendingPose& pose : snapshot.pending) {
        if (!world.is_alive(pose.entity)) {
            continue;
        }
        world.add<engine_api::Transform>(pose.entity, pose.transform);
        if (pose.velocity) {
            world.add<engine_api::PhysicsVelocity>(pose.entity, *pose.velocity);
        } else {
            world.remove<engine_api::PhysicsVelocity>(pose.entity);
        }
    }
    world.resource<engine_api::SimulationRng>() = snapshot.rng;
    world.resource<FixedTime>().set_tick(snapshot.tick);
    for (const Entity entity : world.holders_of<engine_api::OutOfPhysics>()) {
        world.remove<engine_api::OutOfPhysics>(entity);
    }
    for (const BodyEntry& entry : *scene.bodies) {
        if (entry.body.is_static() &&
            (scene.world.bodies().static_flags(entry.body) & engine_physics::static_state::disabled) != 0) {
            world.add<engine_api::OutOfPhysics>(entry.entity);
        }
    }
    sync_body_readouts(world);
    return {};
}

StateHash compute_state_hash(World& world) {
    const auto& physics = world.resource<PhysicsScene>().world;
    std::vector<engine_physics::BodyId> ids;
    physics.bodies().ids_in_key_order(ids);
    const auto retired = std::ranges::count_if(ids, [&physics](engine_physics::BodyId id) {
        return (physics.bodies().static_flags(id) & engine_physics::static_state::retired) != 0;
    });
    return {.value = physics.state_hash(), .bodies = ids.size() - static_cast<std::size_t>(retired)};
}

}  // namespace retreat::engine_physics_app
