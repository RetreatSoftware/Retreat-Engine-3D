#include "retreat_engine_api/net.hpp"

#include <format>

#include "retreat_engine_api/net_interest.hpp"

namespace retreat::engine_api {
namespace {

struct NetContractAdded {};

void publish_messages(World& world) {
    world.resource<TickMessages<NetClientJoined>>().publish();
    world.resource<TickMessages<NetClientLeft>>().publish();
    world.resource<TickMessages<NetClientRejoined>>().publish();
}

}  // namespace

NetIdentityDecision NetIdentityDecision::allow(std::string player_id) {
    return NetIdentityDecision{.verdict = NetIdentityVerdict::Allow, .player_id = std::move(player_id), .reason = {}};
}

NetIdentityDecision NetIdentityDecision::deny(std::string reason) {
    return NetIdentityDecision{.verdict = NetIdentityVerdict::Deny, .player_id = {}, .reason = std::move(reason)};
}

NetIdentityDecision NetIdentityDecision::pending() {
    return NetIdentityDecision{.verdict = NetIdentityVerdict::Pending, .player_id = {}, .reason = {}};
}

NetIdentityDecision AcceptEveryone::check(const NetIdentityRequest& request) {
    return NetIdentityDecision::allow(std::format("guest-{}", request.connection_id));
}

std::optional<std::string_view> NetPlayerIds::player_of(std::uint32_t client_id) const {
    const auto found = by_client.find(client_id);
    if (found == by_client.end()) {
        return std::nullopt;
    }
    return found->second;
}

std::optional<std::uint32_t> NetPlayerIds::client_of(std::string_view player_id) const {
    for (const auto& [client, player] : by_client) {
        if (player == player_id) {
            return client;
        }
    }
    return std::nullopt;
}

void add_net_contract(App& app) {
    World& world = app.world();
    if (world.try_resource<NetContractAdded>() != nullptr) {
        return;
    }
    app.insert_resource(NetContractAdded{});
    world.init_resource<NetCommandSender>();
    world.init_resource<NetClientIdentity>();
    world.init_resource<NetLocalClient>();
    world.init_resource<NetReplaying>();
    world.init_resource<NetInputTick>();
    world.init_resource<NetConnectionState>();
    world.init_resource<NetAllowedCommands>();
    world.init_resource<NetIdentity>();
    world.init_resource<NetPlayerIds>();
    world.init_resource<NetInputQueue>();
    register_net_state<NetServerDriven>(world);
    world.init_resource<TickMessages<NetClientJoined>>();
    world.init_resource<TickMessages<NetClientLeft>>();
    world.init_resource<TickMessages<NetClientRejoined>>();
    app.declare_set(Schedule::FixedFirst, set_desc(net_receive_set));
    app.add_system(Schedule::FixedFirst, system_desc("net.publish_messages", &publish_messages, {net_receive_set}));
}

void allow_client_command(App& app, std::string_view id) {
    add_net_contract(app);
    app.world().resource<NetAllowedCommands>().ids.emplace(id);
}

}  // namespace retreat::engine_api

namespace retreat::engine_api {

Replicated Replicated::of(std::initializer_list<SyncedKind> kinds) {
    Replicated result = local_only();
    for (const SyncedKind kind : kinds) {
        result.pose = result.pose || kind == SyncedKind::Pose;
        result.velocity = result.velocity || kind == SyncedKind::Velocity;
        result.sleeping = result.sleeping || kind == SyncedKind::Sleeping;
    }
    return result;
}

}  // namespace retreat::engine_api
