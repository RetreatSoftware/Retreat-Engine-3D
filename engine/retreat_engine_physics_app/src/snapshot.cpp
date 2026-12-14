#include "retreat_engine_physics_app/snapshot.hpp"

#include <algorithm>
#include <utility>

#include "internal.hpp"
#include "retreat_engine_api/map_zones.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/predicted_spawn.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_physics/fnv1a.hpp"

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

[[nodiscard]] std::optional<RollbackError> missing_bodies(World& world, const PhysicsSnapshot& snapshot,
                                                          std::span<const Entity> removed_on_purpose) {
    const auto on_purpose = [removed_on_purpose](Entity entity) {
        return std::ranges::any_of(removed_on_purpose, [entity](Entity one) { return one.bits == entity.bits; });
    };
    std::vector<std::string> names;
    for (const BodyEntry& entry : *snapshot.bodies) {
        const bool gone = !world.is_alive(entry.entity) || !world.has<PhysicsBody>(entry.entity);
        if (gone && !retired_static(snapshot, entry.body) && !on_purpose(entry.entity)) {
            names.push_back(name_in(snapshot.world, entry.body));
        }
    }
    for (const StateEntity& state : snapshot.states) {
        if (!state.retired && !world.is_alive(state.entity) && !on_purpose(state.entity)) {
            names.push_back(state.name);
        }
    }
    if (names.empty()) {
        return std::nullopt;
    }
    std::ranges::sort(names);
    const auto repeated = std::ranges::unique(names);
    names.erase(repeated.begin(), repeated.end());
    std::string list;
    for (const std::string& name : names) {
        list += (list.empty() ? "`" : ", `") + name + "`";
    }
    return RollbackError{.despawned = std::move(names),
                         .message = "physics bodies or replicated entities " + list +
                                    " were despawned (or lost their "
                                    "PhysicsBody) after the snapshot was captured and cannot be brought back; "
                                    "delay despawning bodies until the rollback window has passed"};
}

[[nodiscard]] std::vector<StateEntity> state_entities(World& world) {
    std::vector<StateEntity> states;
    for (const Entity entity : engine_api::net_state_holders(world)) {
        const auto name = world.name_of(entity);
        states.push_back({.entity = entity,
                          .name = name ? std::string(*name) : std::string("(unnamed)"),
                          .retired = world.has<engine_api::RetiredEntity>(entity)});
    }
    return states;
}

[[nodiscard]] std::vector<std::uint32_t> named_entities(World& world) {
    std::vector<std::uint32_t> named;
    world.for_each_named_in_name_order<>([&named](Entity entity) { named.push_back(entity.bits); });
    std::ranges::sort(named);
    return named;
}

// Replicated entities without a body that were made after the capture.
[[nodiscard]] std::vector<Entity> new_state_entities(World& world, const PhysicsSnapshot& snapshot) {
    std::vector<Entity> made;
    for (const Entity entity : engine_api::net_state_holders(world)) {
        if (!world.has<PhysicsBody>(entity) && !std::ranges::binary_search(snapshot.named, entity.bits) &&
            !std::ranges::binary_search(snapshot.states, entity.bits, {},
                                        [](const StateEntity& state) { return state.entity.bits; })) {
            made.push_back(entity);
        }
    }
    return made;
}

// A predicted spawn is set aside, not destroyed: the replay's spawn takes the same entity again, so it never
// restarts on screen.
void dispose(World& world, const std::vector<Entity>& made) {
    for (const Entity entity : made) {
        if (world.has<engine_api::PredictedSpawn>(entity)) {
            engine_api::remove_net_states(world, entity);
            world.add<engine_api::RetiredEntity>(
                entity, engine_api::RetiredEntity{.since_ns = world.resource<FixedTime>().elapsed_ns()});
        } else {
            static_cast<void>(world.despawn(entity));
        }
    }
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
            .components = engine_api::capture_rollback_components(world),
            .states = state_entities(world),
            .named = named_entities(world)};
}

std::expected<void, RollbackError> restore_physics(World& world, const PhysicsSnapshot& snapshot,
                                                   std::span<const Entity> removed_on_purpose) {
    if (auto refused = missing_bodies(world, snapshot, removed_on_purpose)) {
        return std::unexpected(std::move(*refused));
    }
    const std::vector<Entity> made = new_state_entities(world, snapshot);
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
    // Retired pieces purged since the capture, and bodies removed on purpose, are gone for good.
    if (std::ranges::any_of(*snapshot.bodies,
                            [&world](const BodyEntry& entry) { return !world.is_alive(entry.entity); })) {
        std::vector<BodyEntry> alive;
        for (const BodyEntry& entry : *snapshot.bodies) {
            if (world.is_alive(entry.entity)) {
                alive.push_back(entry);
            } else {
                expect_done(world,
                            entry.body.is_static() ? scene.world.release(entry.body) : scene.world.remove(entry.body));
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
    dispose(world, made);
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
    engine_physics::Fnv1a64 hash;
    physics.hash_state(hash);
    // Module state, when there is any (a world without it hashes as before).
    for (const engine_api::NetValue& value : engine_api::read_net_values(world)) {
        hash.text(value.entity);
        hash.text(value.id);
        hash.byte(value.version);
        const std::uint64_t size = value.data.size();
        hash.word(static_cast<std::uint32_t>(size));
        hash.word(static_cast<std::uint32_t>(size >> 32U));
        for (const std::uint8_t byte : value.data) {
            hash.byte(byte);
        }
    }
    return {.value = hash.value(), .bodies = ids.size() - static_cast<std::size_t>(retired)};
}

}  // namespace retreat::engine_physics_app
