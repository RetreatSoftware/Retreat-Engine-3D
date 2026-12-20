#include "retreat_engine_netcore/replicated.hpp"

#include <algorithm>
#include <bit>
#include <format>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/physics_contract.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_netcore/quantize.hpp"
#include "retreat_engine_physics_app/physics_app.hpp"

namespace retreat::engine_netcore {
namespace {

using engine_api::Entity;
using engine_api::NetValue;
using engine_api::PhysicsBody;
using engine_api::PhysicsBodyKind;
using engine_api::Replicated;
using engine_api::RetiredEntity;
using engine_api::SyncedKind;
using engine_api::Transform;
using engine_api::World;
using engine_physics_app::PhysicsLink;
using engine_physics_app::PhysicsScene;

// An entity a client made from component values alone.
struct MadeFromState {};

bool is_replicated_body(World& world, Entity entity) {
    const auto* body = world.try_get<const PhysicsBody>(entity);
    const auto* replicated = world.try_get<const Replicated>(entity);
    return body != nullptr && body->kind != PhysicsBodyKind::Fixed &&
           (replicated == nullptr || replicated->is_replicated());
}

// Writes the server's synced kinds onto a body; the others keep this machine's prediction.
void move_body(World& world, Entity entity, const BodyState& server) {
    const auto* link = world.try_get<const PhysicsLink>(entity);
    if (link == nullptr) {
        // Made but not yet in the physics world: place the entity, the body is made from it.
        if (server.synced.syncs(SyncedKind::Pose)) {
            world.add<Transform>(entity, Transform{.translation = server.translation, .rotation = server.rotation});
        }
        return;
    }
    if (link->body.is_static()) {
        return;
    }
    auto& physics = world.resource<PhysicsScene>().world;
    const auto& body = physics.bodies().moving(link->body);
    engine_physics::Motion motion{.position = body.position,
                                  .rotation = body.rotation,
                                  .linear = body.linear,
                                  .angular = body.angular,
                                  .sleep_time = body.sleep_time,
                                  .asleep = body.asleep};
    if (server.synced.syncs(SyncedKind::Pose)) {
        motion.position = server.translation;
        motion.rotation = server.rotation;
    }
    if (server.synced.syncs(SyncedKind::Velocity)) {
        motion.linear = server.linear_velocity;
        motion.angular = server.angular_velocity;
    }
    if (server.synced.syncs(SyncedKind::Sleeping)) {
        motion.asleep = server.sleeping;
    }
    if (const auto applied = physics.apply_motion(link->body, motion); !applied.has_value()) {
        engine_core::log_error(world, std::format("net client: cannot apply the server's state of `{}`: {}",
                                                  server.name, engine_physics::describe(applied.error())));
    }
}

// Applies `server`'s bodies; with `only`, just the entities named there. Despawned entities go to `removed`.
void apply_bodies(World& world, const std::vector<BodyState>& server, const std::set<std::string>* only,
                  std::vector<Entity>& removed) {
    const auto wanted = [only](const std::string& name) { return only == nullptr || only->contains(name); };
    std::map<std::string, Entity, std::less<>> live;
    std::set<std::string, std::less<>> retired;
    world.for_each_named_in_name_order<const PhysicsBody>([&](Entity entity, const PhysicsBody&) {
        const std::string name(*world.name_of(entity));
        if (world.has<RetiredEntity>(entity)) {
            retired.insert(name);
        } else {
            live.emplace(name, entity);
        }
    });
    std::vector<std::pair<Entity, const BodyState*>> made;
    for (const BodyState& state : server) {
        // A retired body is not part of the shared state: not matched and never made again.
        if (retired.contains(state.name) || !wanted(state.name)) {
            continue;
        }
        if (const auto found = live.find(state.name); found != live.end()) {
            move_body(world, found->second, state);
            continue;
        }
        // A body is added with its entity, never to an older one: a stand-in made from values goes.
        if (const auto stand_in = world.find_by_name(state.name);
            stand_in.has_value() && world.has<MadeFromState>(*stand_in)) {
            removed.push_back(*stand_in);
            static_cast<void>(world.despawn(*stand_in));
        }
        const auto entity = world.spawn_named(state.name);
        if (!entity.has_value()) {
            engine_core::log_error(
                world, std::format("net client: cannot create the server's body `{}`: the name is taken", state.name));
            continue;
        }
        world.add<Transform>(*entity, Transform{.translation = state.translation, .rotation = state.rotation});
        world.add<PhysicsBody>(*entity, state.description);
        world.add<Replicated>(*entity, state.synced);
        engine_physics_app::add_body_mesh(world, *entity, state.description);
        made.emplace_back(*entity, &state);
    }
    if (!made.empty()) {
        engine_physics_app::create_pending_bodies(world);
        for (const auto& [entity, state] : made) {
            move_body(world, entity, *state);
        }
    }
    for (const auto& [name, entity] : live) {
        const bool listed = std::ranges::binary_search(server, name, {}, &BodyState::name);
        if (!listed && wanted(name) && world.is_alive(entity) && is_replicated_body(world, entity)) {
            removed.push_back(entity);
            static_cast<void>(world.despawn(entity));
        }
    }
    // Their physics bodies go now: the server may list a name again before the next tick's lifecycle.
    if (!removed.empty()) {
        engine_physics_app::drop_orphaned_bodies(world);
    }
}

void apply_values(World& world, const std::vector<NetValue>& server, const std::set<std::string>& keep,
                  const std::set<std::string>* only, std::vector<Entity>& removed) {
    const auto* registry = world.try_resource<engine_api::NetStateRegistry>();
    if (registry == nullptr) {
        return;
    }
    // The entity of each name that can take values; one that already has some wins.
    std::map<std::string, Entity, std::less<>> by_name;
    world.for_each_named_in_name_order<>([&](Entity entity) {
        if (!world.has<RetiredEntity>(entity)) {
            by_name.emplace(std::string(*world.name_of(entity)), entity);
        }
    });
    const std::vector<Entity> holders = engine_api::net_state_holders(world);
    for (const Entity entity : holders) {
        if (const auto name = world.name_of(entity); name && !world.has<RetiredEntity>(entity)) {
            by_name.insert_or_assign(std::string(*name), entity);
        }
    }
    std::set<std::pair<std::string, std::string>> wanted;
    std::set<std::string, std::less<>> listed;
    for (const NetValue& value : server) {
        wanted.emplace(value.entity, value.id);
        listed.insert(value.entity);
    }
    for (const Entity entity : holders) {
        const auto name_view = world.name_of(entity);
        if (!name_view || world.has<RetiredEntity>(entity) || keep.contains(std::string(*name_view)) ||
            (only != nullptr && !only->contains(std::string(*name_view)))) {
            continue;
        }
        const std::string name(*name_view);
        for (const auto& [id, type] : registry->by_id) {
            if (!wanted.contains({name, id})) {
                type.remove(world, entity);
            }
        }
        // An entity without a body exists through its values (a body is removed only by the body list).
        if (!listed.contains(name) && !world.has<PhysicsBody>(entity)) {
            removed.push_back(entity);
            static_cast<void>(world.despawn(entity));
        }
    }
    for (const NetValue& value : server) {
        const engine_api::NetStateType* type = registry->find(value.id);
        if (type == nullptr || (only != nullptr && !only->contains(value.entity))) {
            continue;
        }
        auto found = by_name.find(value.entity);
        if (found == by_name.end() || !world.is_alive(found->second)) {
            // Retired with a body: the server has not removed it yet, this client has.
            if (world.find_by_name(value.entity).has_value()) {
                continue;
            }
            const auto made = world.spawn_named(value.entity);
            if (!made.has_value()) {
                continue;
            }
            world.add<MadeFromState>(*made);
            found = by_name.insert_or_assign(value.entity, *made).first;
        }
        type->write(world, found->second, value.data);
    }
}

// A client that never rewinds keeps a retired entity for nothing, and it holds the name: when the server lists it
// again (it came back into view), it goes, and the server's entity is made anew.
void despawn_retired_listed_again(World& world, const ReplicatedState& server) {
    std::set<std::string_view> listed;
    for (const BodyState& body : server.bodies) {
        listed.insert(body.name);
    }
    for (const NetValue& value : server.values) {
        listed.insert(value.entity);
    }
    std::vector<Entity> gone;
    world.for_each_named_in_name_order<const RetiredEntity>([&](Entity entity, const RetiredEntity&) {
        if (listed.contains(*world.name_of(entity))) {
            gone.push_back(entity);
        }
    });
    for (const Entity entity : gone) {
        static_cast<void>(world.despawn(entity));
    }
    if (!gone.empty()) {
        engine_physics_app::drop_orphaned_bodies(world);
    }
}

// An entity the server still lists is alive, even if this client removed it (bodies are only brought back by a
// rewind: a disabled body fell through its contacts).
void revive_retired(World& world, const std::vector<NetValue>& server, const std::set<std::string>* only) {
    for (const NetValue& value : server) {
        if (only != nullptr && !only->contains(value.entity)) {
            continue;
        }
        const auto found = world.find_by_name(value.entity);
        if (found.has_value() && world.has<RetiredEntity>(*found) && !world.has<PhysicsBody>(*found)) {
            world.remove<RetiredEntity>(*found);
        }
    }
}

}  // namespace

ReplicatedState read_replicated_state(World& world, std::size_t* oversized) {
    ReplicatedState state;
    engine_api::ByteWriter encoded;
    const auto& physics = world.resource<PhysicsScene>().world;
    world.for_each_named_in_name_order<const PhysicsBody, const PhysicsLink>(
        [&](Entity entity, const PhysicsBody& description, const PhysicsLink& link) {
            if (world.has<RetiredEntity>(entity) || link.body.is_static() || !is_replicated_body(world, entity)) {
                return;
            }
            const auto* replicated = world.try_get<const Replicated>(entity);
            const Replicated synced = replicated == nullptr ? Replicated::full() : *replicated;
            const auto& body = physics.bodies().moving(link.body);
            BodyState one;
            one.name = std::string(*world.name_of(entity));
            one.description = description;
            one.synced = synced;
            if (synced.syncs(SyncedKind::Pose)) {
                one.translation = body.position;
                one.rotation = body.rotation;
            }
            if (synced.syncs(SyncedKind::Velocity)) {
                one.linear_velocity = body.linear;
                one.angular_velocity = body.angular;
            }
            if (synced.syncs(SyncedKind::Sleeping)) {
                one.sleeping = body.asleep;
            }
            encoded.clear();
            write_sent_body(encoded, quantize_body(one));
            if (encoded.bytes().size() > max_state_payload_bytes) {
                if (oversized != nullptr) {
                    ++*oversized;
                }
                return;
            }
            state.bodies.push_back(std::move(one));
        });
    std::vector<NetValue> values = engine_api::read_net_values(world);
    state.values.reserve(values.size());
    // Values come sorted by entity: its body is looked at once, not once a value.
    std::string_view looked_up;
    bool body_pending = false;
    for (NetValue& value : values) {
        // Too large to send: the data itself, or with its names more than one message holds.
        // Whatever is far under the limit is not encoded just to measure it: three lengths take at most 3 bytes each
        // below 16 KB, and the version one more.
        constexpr std::size_t framing_bytes_at_most = 16;
        const std::size_t parts = value.entity.size() + value.id.size() + value.data.size();
        bool too_large = value.data.size() > engine_api::max_module_state_bytes;
        if (!too_large && parts + framing_bytes_at_most > max_state_payload_bytes) {
            encoded.clear();
            write_net_value(encoded, value);
            too_large = encoded.bytes().size() > max_state_payload_bytes;
        }
        if (too_large) {
            if (oversized != nullptr) {
                ++*oversized;
            }
            continue;
        }
        if (value.entity != looked_up) {
            const auto found = world.find_by_name(value.entity);
            body_pending = found.has_value() && world.has<PhysicsBody>(*found) && !world.has<PhysicsLink>(*found);
            // Points into `values` until the value moves (below).
            looked_up = value.entity;
        }
        if (body_pending) {
            continue;
        }
        state.values.push_back(std::move(value));
        looked_up = state.values.back().entity;
    }
    return state;
}

std::size_t drop_unusable_values(World& world, ReplicatedState& state) {
    const auto* registry = world.try_resource<engine_api::NetStateRegistry>();
    return std::erase_if(state.values, [registry](const NetValue& value) {
        const engine_api::NetStateType* type = registry == nullptr ? nullptr : registry->find(value.id);
        return type == nullptr || type->version != value.version || !type->decodes(value.data);
    });
}

void apply_server_state(World& world, const ReplicatedState& server, const std::set<std::string>& keep) {
    std::vector<Entity> removed;
    revive_retired(world, server.values, nullptr);
    // Bodies first, so a body made here gets its values.
    apply_bodies(world, server.bodies, nullptr, removed);
    apply_values(world, server.values, keep, nullptr, removed);
    engine_physics_app::sync_body_readouts(world);
}

std::vector<Entity> apply_server_driven(World& world, const ReplicatedState& server, const std::set<std::string>& only,
                                        Retired retired) {
    std::vector<Entity> removed;
    if (only.empty()) {
        return removed;
    }
    if (retired == Retired::Replaced) {
        despawn_retired_listed_again(world, server);
    }
    revive_retired(world, server.values, &only);
    apply_bodies(world, server.bodies, &only, removed);
    apply_values(world, server.values, {}, &only, removed);
    engine_api::sync_net_poses(world);
    engine_physics_app::sync_body_readouts(world);
    return removed;
}

engine_physics_app::PastBodies read_past_bodies(World& world) {
    engine_physics_app::PastBodies past;
    const auto& physics = world.resource<PhysicsScene>().world;
    world.for_each_named_in_name_order<const PhysicsBody, const PhysicsLink>(
        [&](Entity entity, const PhysicsBody& description, const PhysicsLink& link) {
            if (world.has<RetiredEntity>(entity) || link.body.is_static() || !is_replicated_body(world, entity)) {
                return;
            }
            const auto* replicated = world.try_get<const Replicated>(entity);
            if (replicated != nullptr && !replicated->syncs(SyncedKind::Pose)) {
                return;
            }
            const auto& body = physics.bodies().moving(link.body);
            past.insert_or_assign(
                std::string(*world.name_of(entity)),
                engine_physics_app::PastBody{
                    .description = description, .translation = body.position, .rotation = body.rotation});
        });
    world.for_each_named_in_name_order<const engine_api::NetPose>([&](Entity entity, const engine_api::NetPose& pose) {
        if (!world.has<RetiredEntity>(entity) && !world.has<PhysicsBody>(entity)) {
            past.try_emplace(std::string(*world.name_of(entity)),
                             engine_physics_app::PastBody{
                                 .description = {}, .translation = pose.translation, .rotation = pose.rotation});
        }
    });
    return past;
}

void snap_replicated_bodies(World& world) {
    auto& physics = world.resource<PhysicsScene>().world;
    bool moved = false;
    world.for_each_named_in_name_order<const PhysicsBody, const PhysicsLink>(
        [&](Entity entity, const PhysicsBody&, const PhysicsLink& link) {
            if (world.has<RetiredEntity>(entity) || link.body.is_static() || !is_replicated_body(world, entity)) {
                return;
            }
            const auto* replicated = world.try_get<const Replicated>(entity);
            if (replicated != nullptr && !replicated->syncs(SyncedKind::Pose)) {
                return;
            }
            const auto& body = physics.bodies().moving(link.body);
            const auto position = dequantize_vec3(quantize_vec3(body.position, position_step), position_step);
            const auto rotation = dequantize_rotation(quantize_rotation(body.rotation));
            // To the bit: -0 and +0 hash differently.
            const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
            if (bits(position.x) == bits(body.position.x) && bits(position.y) == bits(body.position.y) &&
                bits(position.z) == bits(body.position.z) && bits(rotation.x) == bits(body.rotation.x) &&
                bits(rotation.y) == bits(body.rotation.y) && bits(rotation.z) == bits(body.rotation.z) &&
                bits(rotation.w) == bits(body.rotation.w)) {
                return;
            }
            const engine_physics::Motion motion{.position = position,
                                                .rotation = rotation,
                                                .linear = body.linear,
                                                .angular = body.angular,
                                                .sleep_time = body.sleep_time,
                                                .asleep = body.asleep};
            if (const auto applied = physics.apply_motion(link.body, motion); applied.has_value()) {
                moved = true;
            } else {
                engine_core::log_error(world, std::format("net: cannot snap a body to the wire's steps: {}",
                                                          engine_physics::describe(applied.error())));
            }
        });
    if (moved) {
        engine_physics_app::sync_body_readouts(world);
    }
}

}  // namespace retreat::engine_netcore
