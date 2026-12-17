#include "retreat_engine_netcore/server.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <utility>
#include <variant>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/lag_compensation.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_interest.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_netcore/interest_grid.hpp"
#include "retreat_engine_netcore/replicated.hpp"

namespace retreat::engine_netcore {
namespace {

using engine_api::NetAllowedCommands;
using engine_api::NetCommandSender;
using engine_api::NetIdentity;
using engine_api::NetIdentityDecision;
using engine_api::NetIdentityVerdict;
using engine_api::NetInputTick;
using engine_api::NetPlayerIds;
using engine_api::World;
using engine_net::Channel;
using engine_net::ConnectionId;

constexpr std::size_t max_rejected_lines = 256;

void count_refusal(ServerStats& stats, Refusal refusal) {
    switch (refusal) {
        case Refusal::Muted:
            ++stats.datagrams_muted;
            break;
        case Refusal::DatagramTooLarge:
            ++stats.datagrams_too_large;
            break;
        case Refusal::DatagramRate:
            ++stats.datagrams_rate_limited;
            break;
        case Refusal::InputRate:
            ++stats.inputs_rate_limited;
            break;
        case Refusal::Undecodable:  // counted as undecodable_packets
            break;
        case Refusal::InputShape:
            ++stats.inputs_bad_shape;
            break;
        case Refusal::InputTick:
            ++stats.inputs_bad_tick;
            break;
        case Refusal::InputTooOld:
            ++stats.inputs_too_old;
            break;
        case Refusal::TokenTooLong:
            ++stats.tokens_too_long;
            break;
        case Refusal::WrongChannel:
            ++stats.datagrams_wrong_channel;
            break;
    }
}

struct RefusalCounter {
    const char* name;
    std::uint64_t count;
};

std::array<RefusalCounter, 13> refusal_counters(const ServerStats& stats) {
    return {{{.name = "datagrams_muted", .count = stats.datagrams_muted},
             {.name = "datagrams_too_large", .count = stats.datagrams_too_large},
             {.name = "datagrams_rate_limited", .count = stats.datagrams_rate_limited},
             {.name = "datagrams_wrong_channel", .count = stats.datagrams_wrong_channel},
             {.name = "inputs_rate_limited", .count = stats.inputs_rate_limited},
             {.name = "inputs_bad_shape", .count = stats.inputs_bad_shape},
             {.name = "inputs_bad_tick", .count = stats.inputs_bad_tick},
             {.name = "tokens_too_long", .count = stats.tokens_too_long},
             {.name = "connections_muted", .count = stats.connections_muted},
             {.name = "connections_kicked", .count = stats.connections_kicked},
             {.name = "connections_refused_full", .count = stats.connections_refused_full},
             {.name = "join_timeouts", .count = stats.join_timeouts},
             {.name = "identity_denied", .count = stats.identity_denied}}};
}

// What one broadcast knows about every entity it may send, read from the world once for all clients. Entities are
// the names in the prepared state, in order.
struct Picture {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
    std::vector<std::string_view> names;
    std::vector<InterestEntity> entities;
    std::vector<std::size_t> body_entity;   // of each prepared body
    std::vector<std::size_t> value_entity;  // of each prepared value
    std::map<std::string, coresdk_math::Vec3, std::less<>> positions;
    std::map<std::uint32_t, std::vector<std::string_view>> private_names;
};

// Where a client sees from.
struct Viewer {
    std::string name;
    std::string zone;
    coresdk_math::Vec3 position;
};

Picture picture_of(World& world, const PreparedState& state) {
    Picture picture;
    std::size_t body = 0;
    std::size_t value = 0;
    while (body < state.bodies.size() || value < state.values.size()) {
        const bool take_body =
            body < state.bodies.size() &&
            (value >= state.values.size() || state.bodies[body].wire.name <= state.values[value].value.entity);
        const std::string& name = take_body ? state.bodies[body].wire.name : state.values[value].value.entity;
        const std::size_t index = picture.names.size();
        picture.names.emplace_back(name);
        if (take_body) {
            picture.body_entity.push_back(index);
            picture.positions.insert_or_assign(name,
                                               dequantize_vec3(state.bodies[body].wire.translation, position_step));
            ++body;
        }
        while (value < state.values.size() && state.values[value].value.entity == name) {
            picture.value_entity.push_back(index);
            ++value;
        }
        InterestEntity entity;
        if (const auto found = world.find_by_name(name); found.has_value()) {
            if (const auto* owner = world.try_get<const engine_api::NetPrivateTo>(*found)) {
                entity.private_to = owner->client_id;
                picture.private_names[owner->client_id].emplace_back(name);
            }
            const auto* zone = world.try_get<const engine_api::NetInterestZone>(*found);
            if (zone != nullptr) {
                const auto* transform = world.try_get<const engine_api::Transform>(*found);
                const coresdk_math::Vec3 at = transform == nullptr ? coresdk_math::Vec3{} : transform->translation;
                entity.zoned = ZonedPlace{.at = {.zone = zone->zone, .position = at},
                                          .zone_wide = world.has<engine_api::NetZoneWide>(*found)};
                picture.positions.try_emplace(name, at);
            }
        }
        picture.entities.push_back(entity);
    }
    return picture;
}

std::map<std::uint32_t, Viewer> viewers_of(World& world) {
    std::map<std::uint32_t, Viewer> viewers;
    world.for_each_named_in_name_order<const engine_api::NetViewer, const engine_api::NetInterestZone,
                                       const engine_api::Transform>(
        [&](engine_api::Entity entity, const engine_api::NetViewer& viewer, const engine_api::NetInterestZone& zone,
            const engine_api::Transform& transform) {
            if (!world.has<engine_api::RetiredEntity>(entity)) {
                viewers.try_emplace(viewer.client_id, Viewer{.name = std::string(*world.name_of(entity)),
                                                             .zone = zone.zone,
                                                             .position = transform.translation});
            }
        });
    return viewers;
}

// Sets NetCommandSender for one command, also when the command throws.
class SenderScope {
public:
    SenderScope(World& world, std::uint32_t client_id) : sender_(world.resource<NetCommandSender>()) {
        sender_.client_id = client_id;
    }
    SenderScope(const SenderScope&) = delete;
    SenderScope& operator=(const SenderScope&) = delete;
    SenderScope(SenderScope&&) = delete;
    SenderScope& operator=(SenderScope&&) = delete;
    ~SenderScope() {
        sender_.client_id.reset();
    }

private:
    NetCommandSender& sender_;  // a World resource, which outlives this scope
};

void server_before_tick(World& world) {
    world.resource<NetServer>().before_tick(world);
}

void server_after_tick(World& world) {
    world.resource<NetServer>().after_tick(world);
}

}  // namespace

std::string ServerStats::refusal_breakdown() const {
    std::string named;
    for (const RefusalCounter& counter : refusal_counters(*this)) {
        if (counter.count > 0) {
            named += std::format("{}{}={}", named.empty() ? "" : ", ", counter.name, counter.count);
        }
    }
    return named.empty() ? "none" : named;
}

std::uint64_t ServerStats::refusals() const {
    std::uint64_t sum = 0;
    for (const RefusalCounter& counter : refusal_counters(*this)) {
        sum += counter.count;
    }
    return sum;
}

NetServer::NetServer(const ServerConfig& config, std::unique_ptr<engine_net::ServerTransport> transport)
    : transport_(std::move(transport)),
      limits_(config.limits),
      state_interval_(std::max<std::uint64_t>(config.state_interval_ticks, 1)),
      goodbye_delay_(config.goodbye_delay_ticks),
      send_budget_(config.send_budget_bytes) {}

std::size_t NetServer::client_count() const {
    return static_cast<std::size_t>(
        std::ranges::count_if(connections_, [](const auto& entry) { return entry.second.joined; }));
}

void NetServer::send(ConnectionId to, Channel channel, const ServerMessage& message) {
    const std::vector<std::uint8_t> bytes = encode_server_message(message);
    if (transport_->send(to, channel, bytes) == engine_net::SendOutcome::Sent) {
        stats_.bytes_sent += bytes.size();
    }
}

void NetServer::forget(World& world, ConnectionId id) {
    const auto found = connections_.find(id);
    if (found == connections_.end()) {
        return;
    }
    const bool joined = found->second.joined;
    connections_.erase(found);
    world.resource<NetIdentity>().check->forget(id);
    if (joined) {
        world.resource<engine_api::TickMessages<engine_api::NetClientLeft>>().write({.client_id = id});
        world.resource<NetPlayerIds>().by_client.erase(id);
    }
}

void NetServer::drop(World& world, ConnectionId id, GoodbyeReason reason) {
    send(id, Channel::Reliable, Goodbye{.reason = reason});
    closing_.push_back(Closing{.id = id, .at_tick = tick_ + 1 + goodbye_delay_});
    forget(world, id);
}

bool NetServer::apply(World& world, ConnectionId id, Verdict verdict) {
    if (const auto found = connections_.find(id); found != connections_.end()) {
        const std::uint32_t mutes = found->second.guard.mutes();
        stats_.connections_muted += mutes - found->second.mutes_counted;
        found->second.mutes_counted = mutes;
    }
    if (verdict.kind == VerdictKind::Accept) {
        return true;
    }
    count_refusal(stats_, verdict.refusal);
    if (verdict.kind == VerdictKind::Disconnect) {
        ++stats_.connections_kicked;
        engine_core::log_info(
            world,
            std::format("net server: connection {} disconnected after repeated violations (limits are ServerLimits)",
                        id));
        drop(world, id, GoodbyeReason::Kicked);
    }
    return false;
}

void NetServer::refuse_content(World& world, ConnectionId id, std::uint64_t now, Refusal refusal) {
    const auto found = connections_.find(id);
    if (found == connections_.end()) {
        return;
    }
    // The verdict says Refuse or Disconnect, never Accept; the result carries no news.
    static_cast<void>(apply(world, id, found->second.guard.violation(limits_, now, refusal)));
}

void NetServer::before_tick(World& world) {
    tick_times_.start();
    const std::uint64_t next = tick_ + 1;
    for (const engine_net::ServerEvent& event : transport_->poll()) {
        if (const auto* connected = std::get_if<engine_net::ServerConnected>(&event)) {
            if (connections_.size() >= limits_.max_connections) {
                ++stats_.connections_refused_full;
                engine_core::log_info(
                    world, std::format("net server: connection {} refused: {} connections are open (`max_connections`)",
                                       connected->connection, connections_.size()));
                drop(world, connected->connection, GoodbyeReason::ServerFull);
            } else {
                connections_.insert_or_assign(connected->connection, Connection{.guard = ConnectionGuard(next),
                                                                                .connected_at = next,
                                                                                .received = {},
                                                                                .timing = {},
                                                                                .encoder = {},
                                                                                .seen = {}});
            }
        } else if (const auto* gone = std::get_if<engine_net::ServerDisconnected>(&event)) {
            forget(world, gone->connection);
            std::erase_if(closing_, [&](const Closing& closing) { return closing.id == gone->connection; });
        } else {
            const auto& packet = std::get<engine_net::ServerPacket>(event);
            stats_.bytes_received += packet.bytes.size();
            handle_packet(world, next, packet);
        }
    }

    std::vector<ConnectionId> late;
    for (const auto& [id, connection] : connections_) {
        if (!connection.joined && next >= connection.connected_at + limits_.join_timeout_ticks) {
            late.push_back(id);
        }
    }
    for (const ConnectionId id : late) {
        ++stats_.join_timeouts;
        engine_core::log_info(
            world,
            std::format("net server: connection {} dropped: no accepted hello within {} ticks (`join_timeout_ticks`)",
                        id, limits_.join_timeout_ticks));
        drop(world, id, GoodbyeReason::JoinTimeout);
    }

    std::vector<BufferedInput> due;
    if (const auto found = buffered_.find(next); found != buffered_.end()) {
        due = std::move(found->second);
        buffered_.erase(found);
    }
    std::ranges::stable_sort(due, {}, &BufferedInput::client_id);
    for (const BufferedInput& input : due) {
        // A client that was disconnected after sending runs nothing.
        const auto found = connections_.find(input.client_id);
        if (found == connections_.end() || !found->second.joined) {
            continue;
        }
        found->second.ran_input = std::max(found->second.ran_input, input.tick);
        world.resource<NetInputTick>().begin(input.tick);
        for (const std::string& line : input.lines) {
            run_line(world, input.client_id, line);
        }
        world.resource<NetInputTick>().begin(0);
    }
    tick_times_.next_part();
}

void NetServer::after_tick(World& world) {
    tick_times_.next_part();
    snap_replicated_bodies(world);
    ++tick_;
    world.resource<engine_physics_app::PoseHistory>().record(tick_, read_past_bodies(world),
                                                             engine_api::max_rewind_ticks);
    std::erase_if(closing_, [&](const Closing& closing) {
        if (closing.at_tick > tick_) {
            return false;
        }
        transport_->disconnect(closing.id);
        return true;
    });
    if (tick_ % timing_interval_ticks == 0) {
        send_timing_reports();
    }
    if (tick_ % state_interval_ == 0 && client_count() > 0) {
        broadcast(world);
    }
    tick_times_.finish();
}

// Tells each client that sent inputs how early they arrived.
void NetServer::send_timing_reports() {
    for (auto& [id, connection] : connections_) {
        const std::optional<TimingReport> report = connection.timing.take();
        if (report.has_value() && connection.joined) {
            send(id, Channel::Unreliable, Timing{.report = *report});
        }
    }
}

void NetServer::broadcast(World& world) {
    std::size_t oversized = 0;
    ReplicatedState state = read_replicated_state(world, &oversized);
    if (oversized > 0) {
        stats_.oversized_values += oversized;
        const std::string message = std::format(
            "net server: {} replicated values or bodies are too large to send (a value's data over {} bytes, or "
            "with its names over {}) and are not sent; make them smaller or their names shorter",
            oversized, engine_api::max_module_state_bytes, max_state_payload_bytes);
        engine_core::fail_running_script(world, message);
    }
    const PreparedState prepared = prepare_state(std::move(state));
    send_stats_.encodes += prepared.encodes;
    const Picture picture = picture_of(world, prepared);
    const std::map<std::uint32_t, Viewer> viewers = viewers_of(world);
    const auto* limit = world.try_resource<engine_api::NetInterestRadius>();
    const std::optional<float> radius = limit == nullptr ? std::nullopt : limit->radius;
    const InterestGrid grid(picture.entities, radius);
    for (auto& [id, connection] : connections_) {
        if (!connection.joined || transport_->unreliable_backlogged(id)) {
            continue;
        }
        const auto viewer = viewers.find(id);
        std::optional<engine_api::ZonePosition> from;
        SendContext context;
        context.budget = send_budget_;
        context.positions = &picture.positions;
        if (viewer != viewers.end()) {
            from = engine_api::ZonePosition{.zone = viewer->second.zone, .position = viewer->second.position};
            context.viewer = viewer->second.position;
            context.must.insert(viewer->second.name);
        }
        if (const auto mine = picture.private_names.find(id); mine != picture.private_names.end()) {
            context.must.insert(mine->second.begin(), mine->second.end());
        }
        const InterestAudience audience = grid.audience(id, from, [&](std::size_t index) {
            return std::ranges::binary_search(connection.seen, picture.names[index]);
        });
        // Rewritten in place (sorted as the picture is), so an unchanged audience allocates nothing.
        connection.seen.resize(audience.zoned_visible.size());
        for (std::size_t slot = 0; slot < audience.zoned_visible.size(); ++slot) {
            connection.seen[slot] = picture.names[audience.zoned_visible[slot]];
        }
        StateView view;
        for (std::size_t index = 0; index < prepared.bodies.size(); ++index) {
            if (audience.visible[picture.body_entity[index]]) {
                view.bodies.push_back(&prepared.bodies[index]);
            }
        }
        for (std::size_t index = 0; index < prepared.values.size(); ++index) {
            if (audience.visible[picture.value_entity[index]]) {
                view.values.push_back(&prepared.values[index]);
            }
        }
        EncodedState encoded = connection.encoder.encode(view, context);
        ++send_stats_.broadcasts;
        send_stats_.full_states += encoded.full ? 1U : 0U;
        send_stats_.over_budget += encoded.bytes > send_budget_ ? 1U : 0U;
        send_stats_.held_back += encoded.lists.deferred.size();
        send_stats_.payload_bytes += encoded.bytes;
        send_stats_.encodes += encoded.encodes;
        const bool full = encoded.full;
        const std::uint32_t roster = encoded.roster;
        std::vector<StateLists> chunks = split_into_chunks(std::move(encoded));
        if (chunks.size() > max_state_chunks) {
            engine_core::fail_running_script(
                world, std::format("net server: a state needs {} messages, at most {} fit; replicate less",
                                   chunks.size(), max_state_chunks));
            continue;
        }
        for (std::size_t index = 0; index < chunks.size(); ++index) {
            send(id, Channel::Unreliable,
                 State{.tick = tick_,
                       .input_tick = connection.ran_input,
                       .inputs_received = connection.received.through(),
                       .full = full,
                       .roster = roster,
                       .chunk = static_cast<std::uint32_t>(index),
                       .chunks = static_cast<std::uint32_t>(chunks.size()),
                       .lists = std::move(chunks[index])});
        }
    }
}

void NetServer::handle_packet(World& world, std::uint64_t next, const engine_net::ServerPacket& packet) {
    // A packet from a connection the server does not track (refused or already dropped) is ignored.
    const auto found = connections_.find(packet.from);
    if (found == connections_.end()) {
        return;
    }
    if (!apply(world, packet.from, found->second.guard.admit_datagram(limits_, next, packet.bytes.size()))) {
        return;
    }
    if (packet.channel != Channel::Unreliable) {
        refuse_content(world, packet.from, next, Refusal::WrongChannel);
        return;
    }
    std::expected<ClientMessage, engine_net::WireError> message = decode_client_message(packet.bytes);
    if (!message.has_value()) {
        ++undecodable_packets_;
        refuse_content(world, packet.from, next, Refusal::Undecodable);
        return;
    }
    if (const Hello* hello = std::get_if<Hello>(&*message)) {
        handle_hello(world, next, packet.from, *hello);
    } else {
        handle_input(world, next, packet.from, std::move(std::get<Input>(*message)));
    }
}

void NetServer::handle_hello(World& world, std::uint64_t next, ConnectionId from, const Hello& hello) {
    if (hello.token.has_value() && hello.token->size() > limits_.max_token_bytes) {
        refuse_content(world, from, next, Refusal::TokenTooLong);
        return;
    }
    if (!connections_.at(from).joined) {
        const NetIdentityDecision decision = world.resource<NetIdentity>().check->check(
            {.connection_id = from, .token = hello.token, .resume_of = hello.resume_of, .nonce = hello.nonce});
        if (decision.verdict == NetIdentityVerdict::Pending) {
            // Asked again at the next hello; no welcome until it is decided.
            ++stats_.identity_pending;
            return;
        }
        if (decision.verdict == NetIdentityVerdict::Deny) {
            ++stats_.identity_denied;
            engine_core::log_info(world, std::format("net server: connection {} denied by the identity check: {}", from,
                                                     decision.reason));
            drop(world, from, GoodbyeReason::Denied);
            return;
        }
        std::optional<std::uint32_t> previous;
        if (const auto known = player_clients_.find(decision.player_id); known != player_clients_.end()) {
            previous = known->second;
        }
        const auto older = previous.has_value() ? connections_.find(*previous) : connections_.end();
        if (older != connections_.end() && older->second.joined) {
            ++stats_.connections_replaced;
            if (hello.resume_of.has_value() && *hello.resume_of != *previous) {
                // A reconnect after someone else logged in as this player: the newer login stays.
                drop(world, from, GoodbyeReason::Replaced);
                return;
            }
            engine_core::log_info(
                world,
                std::format("net server: player `{}` joined again as client {}; its older connection {} is closed "
                            "(one connection per player)",
                            decision.player_id, from, *previous));
            drop(world, *previous, GoodbyeReason::Replaced);
        }
        player_clients_.insert_or_assign(decision.player_id, from);
        connections_.at(from).joined = true;
        engine_core::log_info(world,
                              std::format("net server: client {} joined as player `{}`", from, decision.player_id));
        world.resource<NetPlayerIds>().by_client.insert_or_assign(from, decision.player_id);
        world.resource<engine_api::TickMessages<engine_api::NetClientJoined>>().write({.client_id = from});
        if (previous.has_value()) {
            world.resource<engine_api::TickMessages<engine_api::NetClientRejoined>>().write(
                {.client_id = from, .previous_client_id = *previous});
        }
    }
    send(from, Channel::Unreliable, Welcome{.nonce = hello.nonce, .client_id = from, .tick = tick_});
}

void NetServer::handle_input(World& world, std::uint64_t next, ConnectionId from, Input input) {
    // Input from a connection that never said hello is ignored.
    const auto found = connections_.find(from);
    if (found == connections_.end() || !found->second.joined) {
        return;
    }
    if (!apply(world, from, found->second.guard.admit_input(limits_, next))) {
        return;
    }
    // The message's own tick reports the client's timing (also without lines).
    std::optional<Refusal> refusal = check_input_content(limits_, next, input.tick, {});
    for (std::size_t index = 0; !refusal.has_value() && index < input.entries.size(); ++index) {
        refusal = check_input_shape(limits_, input.entries[index].lines);
    }
    if (!refusal.has_value()) {
        refusal = check_entry_ticks(input.tick, input.newest, input.entries);
    }
    // Refused for its tick or not, the client needs to hear how far off it is.
    if (!refusal.has_value() || refusal == Refusal::InputTooOld || refusal == Refusal::InputTick) {
        found->second.timing.record(next, input.tick);
    }
    if (refusal == Refusal::InputTooOld) {
        ++stats_.inputs_too_old;
        return;
    }
    if (refusal.has_value()) {
        refuse_content(world, from, next, *refusal);
        return;
    }
    if (input.tick < next) {
        ++late_inputs_;
    }
    Connection& connection = found->second;
    // A client out of step asks for a full state; each request is answered once.
    if (input.full_wanted > connection.full_served) {
        connection.full_served = input.full_wanted;
        connection.encoder.request_full_state();
    }
    // Each input once, in number order, however many messages repeat it.
    TakenInputs taken = connection.received.take_new(input.tick, std::move(input.entries));
    stats_.inputs_recovered += taken.recovered;
    std::vector<BufferedInput> due;
    bool has_own_tick = false;
    for (InputEntry& entry : taken.fresh) {
        has_own_tick = has_own_tick || entry.tick == input.tick;
        due.push_back(BufferedInput{.client_id = from, .tick = entry.tick, .lines = std::move(entry.lines)});
    }
    // A tick without lines still runs (empty), so ran_input follows the client's ticks; only when the server has
    // every input up to the client's newest, so an input still on its way does not count as run.
    if (connection.received.has_all(input.newest) && !has_own_tick) {
        due.push_back(BufferedInput{.client_id = from, .tick = input.tick, .lines = {}});
    }
    for (BufferedInput& one : due) {
        if (check_input_content(limits_, next, one.tick, one.lines) == Refusal::InputTooOld) {
            ++stats_.inputs_too_old;
            continue;
        }
        const std::uint64_t target = schedule_input(next, one.tick, connection.spread_end);
        buffered_[target].push_back(std::move(one));
    }
}

void NetServer::run_line(World& world, std::uint32_t client_id, const std::string& line) {
    constexpr std::string_view spaces = " \t\r\n";
    const std::size_t start = line.find_first_not_of(spaces);
    std::string_view command;
    if (start != std::string::npos) {
        command = std::string_view(line).substr(start);
        command = command.substr(0, command.find_first_of(spaces));
    }
    if (!world.resource<NetAllowedCommands>().ids.contains(command)) {
        reject_line(std::format("`{}`: command `{}` is not allowed from clients", line, command));
        return;
    }
    const SenderScope sender(world, client_id);
    if (const engine_api::CommandResult result = engine_api::run_command_line(world, line); !result.has_value()) {
        reject_line(std::format("`{}`: {}", line, result.error().message));
    }
}

void NetServer::reject_line(std::string text) {
    rejected_lines_.push_back(std::move(text));
    if (rejected_lines_.size() > max_rejected_lines) {
        rejected_lines_.pop_front();
    }
}

void install_server(engine_api::App& app, const ServerConfig& config,
                    std::unique_ptr<engine_net::ServerTransport> transport) {
    for (const std::string& id : config.allowed_commands) {
        engine_api::allow_client_command(app, id);
    }
    engine_api::add_net_contract(app);
    app.insert_resource(NetServer(config, std::move(transport)));
    app.add_system(
        engine_api::Schedule::FixedFirst,
        engine_api::system_desc("net.server_before_tick", &server_before_tick, {}, {}, {engine_api::net_receive_set}));
    app.add_system(engine_api::Schedule::FixedLast,
                   engine_api::system_desc("net.server_after_tick", &server_after_tick));
}

}  // namespace retreat::engine_netcore
