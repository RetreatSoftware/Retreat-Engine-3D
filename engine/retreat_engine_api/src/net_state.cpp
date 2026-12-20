#include "retreat_engine_api/net_state.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "retreat_coresdk_math/trig.hpp"
#include "retreat_engine_api/character_motion.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"

namespace retreat::engine_api {

const NetStateType* NetStateRegistry::find(std::string_view id) const {
    const auto found = by_id.find(id);
    return found == by_id.end() ? nullptr : &found->second;
}

void add_net_state(World& world, const NetStateType& type) {
    if (type.id.empty() || type.id.find_first_of(" \t\r\n") != std::string::npos) {
        throw FatalError("register_net_state: the id `" + type.id + "` is not one word; use `module.thing`");
    }
    auto& registry = world.init_resource<NetStateRegistry>();
    const auto [found, added] = registry.by_id.try_emplace(type.id, type);
    if (!added && found->second.type != type.type) {
        throw FatalError("register_net_state: the id `" + type.id + "` is taken by another type; choose another");
    }
}

std::vector<NetValue> read_net_values(World& world) {
    std::vector<NetValue> values;
    const NetStateRegistry* registry = world.try_resource<NetStateRegistry>();
    if (registry == nullptr) {
        return values;
    }
    // Every (entity, type) pair, in registry order (by id) within an entity. The name and the retired flag are looked
    // up once per entity, not once per value: they cost a map lookup and two liveness checks each.
    struct Held {
        Entity entity;
        const std::string* id = nullptr;
        const NetStateType* type = nullptr;
    };
    std::vector<Held> held;
    for (const auto& [id, type] : registry->by_id) {
        for (const Entity entity : type.entities(world)) {
            held.push_back({.entity = entity, .id = &id, .type = &type});
        }
    }
    if (held.empty()) {
        return values;
    }
    std::ranges::stable_sort(held, {}, [](const Held& one) { return one.entity.bits; });
    struct Group {
        std::string_view name;
        std::size_t first = 0;
        std::size_t end = 0;
    };
    std::vector<Group> groups;
    for (std::size_t first = 0; first < held.size();) {
        std::size_t end = first + 1;
        while (end < held.size() && held[end].entity.bits == held[first].entity.bits) {
            ++end;
        }
        const Entity entity = held[first].entity;
        const auto name = world.name_of(entity);
        if (name.has_value() && !world.has<RetiredEntity>(entity)) {
            groups.push_back({.name = *name, .first = first, .end = end});
        }
        first = end;
    }
    // Names are unique except for transient duplicates; the value order then also depends on the data, so those
    // (rare) cases take the full sort below.
    std::ranges::stable_sort(groups, {}, &Group::name);
    bool shared_name = false;
    for (std::size_t index = 1; index < groups.size() && !shared_name; ++index) {
        shared_name = groups[index].name == groups[index - 1].name;
    }
    values.reserve(held.size());
    for (const Group& group : groups) {
        for (std::size_t index = group.first; index < group.end; ++index) {
            const Held& one = held[index];
            if (auto data = one.type->read(world, one.entity)) {
                values.push_back({.entity = std::string(group.name),
                                  .id = *one.id,
                                  .version = one.type->version,
                                  .data = std::move(*data)});
            }
        }
    }
    if (shared_name) {
        std::ranges::sort(values, [](const NetValue& a, const NetValue& b) {
            return std::tie(a.entity, a.id, a.data) < std::tie(b.entity, b.id, b.data);
        });
    }
    return values;
}

std::vector<Entity> net_state_holders(World& world) {
    std::vector<Entity> holders;
    const NetStateRegistry* registry = world.try_resource<NetStateRegistry>();
    if (registry == nullptr) {
        return holders;
    }
    for (const auto& [id, type] : registry->by_id) {
        const std::vector<Entity> entities = type.entities(world);
        holders.insert(holders.end(), entities.begin(), entities.end());
    }
    std::ranges::sort(holders, {}, &Entity::bits);
    const auto repeated = std::ranges::unique(holders, {}, &Entity::bits);
    holders.erase(repeated.begin(), repeated.end());
    return holders;
}

void remove_net_states(World& world, Entity entity) {
    if (const NetStateRegistry* registry = world.try_resource<NetStateRegistry>()) {
        for (const auto& [id, type] : registry->by_id) {
            type.remove(world, entity);
        }
    }
}

void sync_net_poses(World& world) {
    for (const Entity entity : world.holders_of<NetPose>()) {
        if (world.has<RetiredEntity>(entity)) {
            continue;
        }
        const NetPose pose = world.get<const NetPose>(entity);
        if (!world.has<Transform>(entity)) {
            world.add<Transform>(entity);
        }
        auto& transform = world.get<Transform>(entity);
        transform.translation = pose.translation;
        transform.rotation = pose.rotation;
    }
}

bool CharacterGround::net_matches(const CharacterGround& server) const {
    const float x = normal.x - server.normal.x;
    const float y = normal.y - server.normal.y;
    const float z = normal.z - server.normal.z;
    return grounded == server.grounded && (x * x) + (y * y) + (z * z) < 0.01F * 0.01F;
}

bool NetPose::net_matches(const NetPose& server) const {
    constexpr float tolerance = 1.0e-3F;
    const coresdk_math::Vec3 apart = translation - server.translation;
    if (coresdk_math::dot(apart, apart) > tolerance * tolerance) {
        return false;
    }
    // The angle of the rotation from one to the other: 2 atan2(|vector part|, |w|). Exact for small angles.
    const coresdk_math::Quat a = rotation;
    const coresdk_math::Quat b = server.rotation;
    const float w = (a.w * b.w) + (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
    const float x = (a.w * b.x) - (a.x * b.w) - (a.y * b.z) + (a.z * b.y);
    const float y = (a.w * b.y) + (a.x * b.z) - (a.y * b.w) - (a.z * b.x);
    const float z = (a.w * b.z) - (a.x * b.y) + (a.y * b.x) - (a.z * b.w);
    const float vector = std::sqrt((x * x) + (y * y) + (z * z));
    return 2.0F * coresdk_math::arctangent2(vector, std::fabs(w)) <= tolerance;
}

}  // namespace retreat::engine_api
