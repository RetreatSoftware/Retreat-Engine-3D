#include "retreat_engine_netcore/commands.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_netcore/client.hpp"
#include "retreat_engine_netcore/server.hpp"

namespace retreat::engine_netcore {
namespace {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::World;

constexpr const char* not_networked =
    "this app is neither a network server nor a client (start it with `--server <port>` or `--connect <url>`)";

std::unexpected<engine_api::CommandError> fail(const CommandArgs& args, const std::string& message) {
    return std::unexpected(args.failure(message));
}

CommandResult send_command(World& world, const CommandArgs& args) {
    std::string line;
    for (const std::string& word : args.rest(0)) {
        line += line.empty() ? word : " " + word;
    }
    if (line.empty()) {
        return fail(args, "give the command line to send, e.g. `net.send physics.push a 1 0 0`");
    }
    auto* client = world.try_resource<NetClient>();
    if (client == nullptr) {
        return fail(args,
                    "this app is not a network client; start it with `--connect <url>` (or the page URL "
                    "`?connect=<url>`)");
    }
    if (!client->joined()) {
        return fail(args,
                    "the client has not joined the server yet; wait with `wait <ticks>` and check "
                    "`assert.net_joined`");
    }
    client->queue_input(std::move(line));
    return CommandOutcome::proceed();
}

CommandResult drop_link_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    auto* client = world.try_resource<NetClient>();
    if (client == nullptr || !client->drop_link(world)) {
        return fail(args, "there is no joined server connection to drop");
    }
    return CommandOutcome::proceed();
}

CommandResult identify_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto token = args.parse<std::string>(0, "token");
    if (!token) {
        return std::unexpected(token.error());
    }
    if (token->size() > engine_api::max_identity_token_bytes) {
        return fail(args, std::format("the token has {} bytes; at most {} fit in a hello", token->size(),
                                      engine_api::max_identity_token_bytes));
    }
    world.resource<engine_api::NetClientIdentity>().token = *token;
    return CommandOutcome::proceed();
}

CommandResult assert_player_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto client = args.parse<std::uint32_t>(0, "client id");
    if (!client) {
        return std::unexpected(client.error());
    }
    const auto expected = args.parse<std::string>(1, "player id");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    if (world.try_resource<NetServer>() == nullptr) {
        return fail(args, "only a server knows player ids; run this on the server");
    }
    const auto& ids = world.resource<engine_api::NetPlayerIds>();
    const std::optional<std::string_view> actual = ids.player_of(*client);
    if (actual == *expected) {
        return CommandOutcome::proceed();
    }
    if (actual.has_value()) {
        return fail(args, std::format("client {} joined as player `{}`, expected `{}`", *client, *actual, *expected));
    }
    std::string joined;
    for (const auto& [id, player] : ids.by_client) {
        joined += std::format("{}{}: \"{}\"", joined.empty() ? "" : ", ", id, player);
    }
    return fail(args, std::format("client {} has not joined; joined clients: {{{}}}", *client, joined));
}

CommandResult status_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    if (const auto* server = world.try_resource<NetServer>()) {
        engine_core::log_info(
            world, std::format("net server: tick {}, {} clients, {} late inputs, {} refused lines", server->tick(),
                               server->client_count(), server->late_inputs(), server->rejected_lines().size()));
    } else if (const auto* client = world.try_resource<NetClient>()) {
        const auto round_trip = client->measured_round_trip();
        engine_core::log_info(world,
                              std::format("net client {}: {}, tick {}, round trip {} ticks, {} states, {} reconnects",
                                          client->id(), client->joined() ? "joined" : "not joined", client->tick(),
                                          round_trip.has_value() ? std::to_string(*round_trip) : "unknown",
                                          client->stats().states_received, client->stats().reconnects));
    } else {
        engine_core::log_info(world, "net: single player (no --server or --connect)");
    }
    return CommandOutcome::proceed();
}

CommandResult assert_joined_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const auto* client = world.try_resource<NetClient>();
    if (client == nullptr) {
        return fail(args, "this app is not a network client");
    }
    if (!client->joined()) {
        const std::string& why = world.resource<engine_api::NetConnectionState>().message;
        return fail(args, why.empty() ? std::string("the client has not joined the server yet")
                                      : std::format("the client has not joined the server: {}", why));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_clients_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::uint32_t>(0, "count");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto* server = world.try_resource<NetServer>();
    if (server == nullptr) {
        return fail(args, "this app is not a network server (start it with `--server <port>`)");
    }
    if (server->client_count() != *expected) {
        return fail(args, std::format("the server knows {} clients, expected {}", server->client_count(), *expected));
    }
    return CommandOutcome::proceed();
}

CommandResult bodies_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    world.for_each_named_in_name_order<const engine_api::PhysicsBody, const engine_api::Transform>(
        [&world](engine_api::Entity entity, const engine_api::PhysicsBody&, const engine_api::Transform& transform) {
            if (!world.has<engine_api::RetiredEntity>(entity)) {
                engine_core::log_info(
                    world, std::format("net-body {} {:.4f} {:.4f} {:.4f}", *world.name_of(entity),
                                       transform.translation.x, transform.translation.y, transform.translation.z));
            }
        });
    return CommandOutcome::proceed();
}

CommandResult states_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    for (const engine_api::NetValue& value : engine_api::read_net_values(world)) {
        std::string data;
        for (const std::uint8_t byte : value.data) {
            data += std::format("{:02x}", byte);
        }
        engine_core::log_info(world, std::format("net-state {} {} v{} {}", value.entity, value.id,
                                                 static_cast<unsigned>(value.version), data));
    }
    return CommandOutcome::proceed();
}

CommandResult remove_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto entity = world.find_by_name(*name);
    if (!entity.has_value() || world.has<engine_api::RetiredEntity>(*entity)) {
        return fail(args, std::format("there is no entity named `{}`", *name));
    }
    world.add<engine_api::RemoveNetEntity>(*entity);
    return CommandOutcome::proceed();
}

struct NetCounters {
    const char* role = "";
    std::uint64_t bytes_sent = 0;
    std::uint64_t bytes_received = 0;
    std::uint64_t input_bytes_repeated = 0;  // clients only
    std::optional<std::uint64_t> corrections;
    std::optional<std::uint64_t> late_inputs;
    std::optional<std::uint64_t> refusals;
};

std::optional<NetCounters> read_counters(World& world) {
    if (const auto* server = world.try_resource<NetServer>()) {
        return NetCounters{.role = "server",
                           .bytes_sent = server->stats().bytes_sent,
                           .bytes_received = server->stats().bytes_received,
                           .corrections = std::nullopt,
                           .late_inputs = server->late_inputs(),
                           .refusals = server->stats().refusals()};
    }
    if (const auto* client = world.try_resource<NetClient>()) {
        return NetCounters{.role = "client",
                           .bytes_sent = client->stats().bytes_sent,
                           .bytes_received = client->stats().bytes_received,
                           .input_bytes_repeated = client->stats().input_bytes_repeated,
                           .corrections = client->stats().corrections,
                           .late_inputs = std::nullopt,
                           .refusals = std::nullopt};
    }
    return std::nullopt;
}

CommandResult stats_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const std::optional<NetCounters> counters = read_counters(world);
    if (!counters) {
        return fail(args, not_networked);
    }
    engine_core::log_info(
        world,
        std::format("net-stats role={} bytes_sent={} bytes_received={} corrections={} late_inputs={} "
                    "refusals={}",
                    counters->role, counters->bytes_sent, counters->bytes_received, counters->corrections.value_or(0),
                    counters->late_inputs.value_or(0), counters->refusals.value_or(0)));
    if (std::string_view(counters->role) == "client") {
        engine_core::log_info(world, std::format("net-send-inputs repeated_bytes={}", counters->input_bytes_repeated));
    }
    // How long this client's inputs wait in the server, and how fast its clock runs to correct it.
    if (const auto* client = world.try_resource<NetClient>()) {
        const std::optional<std::int64_t> wait = client->stats().input_wait_ticks;
        engine_core::log_info(
            world, std::format("net-pacing input_wait_ticks={} clock_speed={:.3f} catch_up_ticks={} resyncs={}",
                               wait.has_value() ? std::to_string(*wait) : std::string("none"),
                               client->pacing().time_scale(), client->stats().catch_up_ticks, client->stats().resyncs));
    }
    if (const auto* server = world.try_resource<NetServer>()) {
        const ServerStats& stats = server->stats();
        engine_core::log_info(
            world,
            std::format("net-stats-detail refusals: {}; inputs_too_old={} inputs_recovered={} identity_pending={} "
                        "connections_replaced={} undecodable_packets={}",
                        stats.refusal_breakdown(), stats.inputs_too_old, stats.inputs_recovered, stats.identity_pending,
                        stats.connections_replaced, server->undecodable_packets()));
        const SendStats& sent = server->send_stats();
        engine_core::log_info(
            world,
            std::format("net-send broadcasts={} full_states={} over_budget={} held_back={} payload_bytes={}",
                        sent.broadcasts, sent.full_states, sent.over_budget, sent.held_back, sent.payload_bytes));
    }
    if (const auto* client = world.try_resource<NetClient>()) {
        engine_core::log_info(world, std::format("net-receive stale_entities={} full_requests={}",
                                                 client->stats().stale_entities, client->stats().full_requests));
    }
    return CommandOutcome::proceed();
}

CommandResult tick_time_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const auto* server = world.try_resource<NetServer>();
    if (server == nullptr) {
        return fail(args, "only a network server measures its tick time");
    }
    const TickTimeSummary summary = server->tick_times().summary();
    engine_core::log_info(
        world, std::format("net-tick-time ticks={} avg_ms={:.3f} max_ms={:.3f} recent_avg_ms={:.3f} "
                           "recent_max_ms={:.3f} over_budget={} recent_inputs_ms={:.3f} recent_simulation_ms={:.3f} "
                           "recent_send_ms={:.3f}",
                           summary.ticks, summary.avg_ms, summary.max_ms, summary.recent_avg_ms, summary.recent_max_ms,
                           summary.over_budget, summary.recent_parts_ms[0], summary.recent_parts_ms[1],
                           summary.recent_parts_ms[2]));
    return CommandOutcome::proceed();
}

CommandResult assert_tick_time_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto limit = args.parse<double>(0, "ms");
    if (!limit) {
        return std::unexpected(limit.error());
    }
    const auto* server = world.try_resource<NetServer>();
    if (server == nullptr) {
        return fail(args, "only a network server measures its tick time");
    }
    const TickTimeSummary summary = server->tick_times().summary();
    if (summary.ticks == 0) {
        return fail(args, "the server has not simulated a tick yet");
    }
    if (summary.recent_avg_ms < *limit) {
        return CommandOutcome::proceed();
    }
    return fail(args, std::format("the recent ticks take {:.3f} ms on average (max {:.3f}), not below {} ms",
                                  summary.recent_avg_ms, summary.recent_max_ms, *limit));
}

CommandResult assert_input_wait_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto limit = args.parse<std::int64_t>(0, "ticks");
    if (!limit) {
        return std::unexpected(limit.error());
    }
    const auto* client = world.try_resource<NetClient>();
    if (client == nullptr) {
        return fail(args, "this app is not a network client");
    }
    const std::optional<std::int64_t> wait = client->stats().input_wait_ticks;
    if (!wait.has_value()) {
        return fail(args, "the server has not reported on this client's inputs yet");
    }
    if (*wait <= *limit) {
        return CommandOutcome::proceed();
    }
    return fail(args, std::format("inputs wait {} ticks in the server, at most {} allowed", *wait, *limit));
}

CommandResult assert_bytes_below_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto direction = args.parse<std::string>(0, "direction");
    if (!direction) {
        return std::unexpected(direction.error());
    }
    if (*direction != "sent" && *direction != "sent_new" && *direction != "received") {
        return fail(args, std::format("direction `{}` is not `sent`, `sent_new` or `received`", *direction));
    }
    const auto limit = args.parse<std::uint64_t>(1, "bytes");
    if (!limit) {
        return std::unexpected(limit.error());
    }
    const std::optional<NetCounters> counters = read_counters(world);
    if (!counters) {
        return fail(args, not_networked);
    }
    // `sent_new`: what was sent without the input entries repeated while waiting for acknowledgements, which grow
    // with how late those are (a busy PC) and not with what the client has to say.
    const std::uint64_t actual = *direction == "sent"       ? counters->bytes_sent
                                 : *direction == "sent_new" ? counters->bytes_sent - counters->input_bytes_repeated
                                                            : counters->bytes_received;
    if (actual >= *limit) {
        return fail(args, std::format("{} {} bytes, expected fewer than {}", *direction, actual, *limit));
    }
    return CommandOutcome::proceed();
}

// The shared shape of the server-only `assert.net_*_at_most` commands.
CommandResult check_at_most(World& world, const CommandArgs& args, const char* what,
                            std::optional<std::uint64_t> NetCounters::* counter) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto limit = args.parse<std::uint64_t>(0, "count");
    if (!limit) {
        return std::unexpected(limit.error());
    }
    const std::optional<NetCounters> counters = read_counters(world);
    if (!counters) {
        return fail(args, not_networked);
    }
    const std::optional<std::uint64_t> actual = (*counters).*counter;
    if (!actual) {
        return fail(args, std::format("{} only exists on a network {}, this app is a network {}", what,
                                      counter == &NetCounters::corrections ? "client" : "server", counters->role));
    }
    if (*actual > *limit) {
        std::string message = std::format("{} is {}, at most {} allowed", what, *actual, *limit);
        if (counter == &NetCounters::refusals) {
            message += ": " + world.resource<NetServer>().stats().refusal_breakdown();
        }
        return fail(args, message);
    }
    return CommandOutcome::proceed();
}

CommandResult assert_late_inputs_command(World& world, const CommandArgs& args) {
    return check_at_most(world, args, "the late input count", &NetCounters::late_inputs);
}

CommandResult assert_corrections_command(World& world, const CommandArgs& args) {
    return check_at_most(world, args, "the correction count", &NetCounters::corrections);
}

CommandResult assert_refusals_command(World& world, const CommandArgs& args) {
    return check_at_most(world, args, "the refusal count", &NetCounters::refusals);
}

}  // namespace

void install_net_commands(engine_api::App& app) {
    engine_api::add_net_contract(app);
    using engine_api::register_command;
    register_command(app, "net.bodies", "net.bodies", &bodies_command);
    register_command(app, "net.states", "net.states", &states_command);
    register_command(app, "net.remove", "net.remove <name>", &remove_command);
    register_command(app, "assert.net_corrections_at_most", "assert.net_corrections_at_most <count>",
                     &assert_corrections_command);
    register_command(app, "net.send", "net.send <command line...>", &send_command);
    register_command(app, "net.drop_link", "net.drop_link", &drop_link_command);
    register_command(app, "net.identify", "net.identify <token>", &identify_command);
    register_command(app, "assert.net_player", "assert.net_player <client id> <player id>", &assert_player_command);
    register_command(app, "net.status", "net.status", &status_command);
    register_command(app, "assert.net_joined", "assert.net_joined", &assert_joined_command);
    register_command(app, "assert.net_clients", "assert.net_clients <count>", &assert_clients_command);
    register_command(app, "net.stats", "net.stats", &stats_command);
    register_command(app, "assert.net_bytes_below", "assert.net_bytes_below <sent|sent_new|received> <bytes>",
                     &assert_bytes_below_command);
    register_command(app, "assert.net_late_inputs_at_most", "assert.net_late_inputs_at_most <count>",
                     &assert_late_inputs_command);
    register_command(app, "assert.net_refusals_at_most", "assert.net_refusals_at_most <count>",
                     &assert_refusals_command);
    register_command(app, "assert.net_input_wait_at_most", "assert.net_input_wait_at_most <ticks>",
                     &assert_input_wait_command);
    register_command(app, "net.tick_time", "net.tick_time", &tick_time_command);
    register_command(app, "assert.net_tick_time_below", "assert.net_tick_time_below <ms>", &assert_tick_time_command);
}

}  // namespace retreat::engine_netcore
