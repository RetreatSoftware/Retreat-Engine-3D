#include "retreat_engine_api/predicted_spawn.hpp"

#include <string>

#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/retired.hpp"

namespace retreat::engine_api {
namespace {

std::string next_name(NetInputTick& input, std::string_view kind, World& world) {
    const NetCommandSender* sender = world.try_resource<NetCommandSender>();
    const std::string owner =
        sender != nullptr && sender->client_id.has_value() ? std::to_string(*sender->client_id) : "local";
    const std::string name = std::string(kind) + "/" + owner + "/";
    if (input.tick != 0) {
        return name + std::to_string(input.tick) + "/" + std::to_string(input.spawned++);
    }
    return name + "local/" + std::to_string(input.local_spawns++);
}

}  // namespace

Entity spawn_predicted(World& world, std::string_view kind) {
    auto& input = world.init_resource<NetInputTick>();
    const std::string name = next_name(input, kind, world);
    Entity entity{};
    if (const auto found = world.find_by_name(name)) {
        // A rewind set the same entity aside; the replay brings it back instead of making another. Values of the
        // first run (an "exploded" flag added later) must not survive into the replay.
        entity = *found;
        if (!world.has<PredictedSpawn>(entity) || !world.has<RetiredEntity>(entity)) {
            throw FatalError("spawn_predicted: the name `" + name + "` is taken; use a kind no other spawn uses");
        }
        remove_net_states(world, entity);
        world.remove<RetiredEntity>(entity);
    } else {
        const auto spawned = world.spawn_named(name);
        if (!spawned.has_value()) {
            throw FatalError("spawn_predicted: cannot name an entity `" + name + "`");
        }
        entity = *spawned;
    }
    if (input.tick != 0) {
        world.add<PredictedSpawn>(entity, PredictedSpawn{.input_tick = input.tick, .confirmed = false});
    }
    return entity;
}

}  // namespace retreat::engine_api
