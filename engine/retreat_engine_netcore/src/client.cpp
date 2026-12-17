#include "retreat_engine_netcore/client.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <utility>
#include <variant>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/lag_compensation.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_interest.hpp"
#include "retreat_engine_api/net_pose.hpp"
#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_api/predicted_spawn.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/quit_hooks.hpp"
#include "retreat_engine_core/store_install.hpp"
#include "retreat_engine_core/view_install.hpp"
#include "retreat_engine_netcore/replicated.hpp"
#include "retreat_engine_netcore/tick_pacing.hpp"

namespace retreat::engine_netcore {
namespace {

using engine_api::NetClientIdentity;
using engine_api::NetCommandSender;
using engine_api::NetConnectionState;
using engine_api::NetInputQueue;
using engine_api::NetInputTick;
using engine_api::NetLink;
using engine_api::NetLocalClient;
using engine_api::World;
using engine_net::Channel;

constexpr std::size_t max_rejected_lines = 256;
// Other players are drawn about 100 ms behind the newest state: ticks, the correction towards it and the jump.
constexpr double view_delay_ticks = 6.0;
constexpr double view_correction = 0.05;
constexpr double view_snap_ticks = 32.0;
constexpr std::uint64_t pose_history_ticks = engine_api::max_rewind_ticks * 4;

// Marks the predicted spawns the server lists as confirmed, and returns the names of those it cannot list yet: it
// has not run inputs far enough past the one that made them.
std::set<std::string> awaited_spawns(World& world, std::uint64_t input_tick, const ReplicatedState& server) {
    std::set<std::string, std::less<>> listed;
    for (const engine_api::NetValue& value : server.values) {
        listed.insert(value.entity);
    }
    std::set<std::string> awaited;
    world.for_each_named_in_name_order<engine_api::PredictedSpawn>(
        [&](engine_api::Entity entity, engine_api::PredictedSpawn& spawn) {
            const std::string name(*world.name_of(entity));
            if (listed.contains(name)) {
                spawn.confirmed = true;
            } else if (!spawn.confirmed && input_tick < spawn.input_tick + engine_api::prediction_reorder_ticks) {
                awaited.insert(name);
            }
        });
    return awaited;
}

// The entities only the server simulates, by the values of either side.
std::set<std::string> server_driven_names(const ReplicatedState& server, const ReplicatedState& predicted) {
    std::set<std::string> names;
    for (const ReplicatedState* state : {&server, &predicted}) {
        for (const engine_api::NetValue& value : state->values) {
            if (value.id == engine_api::NetServerDriven::net.id) {
                names.insert(value.entity);
            }
        }
    }
    return names;
}

void client_receive(World& world) {
    world.resource<NetClient>().receive(world);
}
void client_before_tick(World& world) {
    world.resource<NetClient>().before_tick(world);
}
void client_after_tick(World& world) {
    world.resource<NetClient>().after_tick(world);
}
void client_drawn_past(World& world) {
    world.resource<NetClient>().draw_past(world);
}
void close_on_quit(World& world) {
    world.resource<NetClient>().close(world);
}

}  // namespace

NetClient::NetClient(ClientConfig config, engine_net::ConnectClientTransport connect)
    : config_(std::move(config)), connect_(std::move(connect)) {
    open_transport();
}

void NetClient::open_transport() {
    transport_ = std::make_unique<engine_net::DeferredClientTransport>(connect_);
    connected_ = false;
    hello_first_sent_at_.reset();
}

void NetClient::reconnect_later(std::uint64_t at_step) {
    transport_.reset();
    next_attempt_step_ = at_step;
}

void NetClient::give_up(World& world, std::string why) {
    phase_ = Phase::Over;
    lost_at_step_.reset();
    next_attempt_step_.reset();
    if (transport_ != nullptr) {
        transport_->close();
        transport_.reset();
    }
    world.resource<NetLocalClient>().client_id.reset();
    set_clock_speed(world, 1.0F);
    engine_core::log_error(world, std::format("net client: {}", why));
    auto& state = world.resource<NetConnectionState>();
    state.link = NetLink::Lost;
    state.message = std::move(why);
}

void NetClient::close(World& world) {
    if (phase_ == Phase::Over) {
        return;
    }
    phase_ = Phase::Over;
    next_attempt_step_.reset();
    lost_at_step_.reset();
    if (transport_ != nullptr) {
        transport_->close();
    }
    world.resource<NetLocalClient>().client_id.reset();
    auto& state = world.resource<NetConnectionState>();
    state.link = NetLink::Offline;
    state.message = "this client left";
}

void NetClient::on_disconnect(World& world, const std::string& why) {
    if (phase_ == Phase::Running) {
        phase_ = Phase::Connecting;
        resume_of_ = id_;
        lost_at_step_ = steps_;
        unacknowledged_ = UnacknowledgedInputs{};
        pending_inputs_.clear();
        reset_replication();
        world.resource<NetLocalClient>().client_id.reset();
        set_clock_speed(world, 1.0F);
        auto& state = world.resource<NetConnectionState>();
        state.link = NetLink::Reconnecting;
        state.message = std::format("the connection was lost ({}); joining again", why);
        engine_core::log_info(world, std::format("net client: {}", state.message));
        reconnect_later(steps_);
    } else if (lost_at_step_.has_value() && !connected_) {
        reconnect_later(steps_ + config_.reconnect_retry_ticks);
    } else {
        give_up(world, std::format("the connection to the server ended: {}", why));
    }
}

bool NetClient::drop_link(World& world) {
    if (phase_ != Phase::Running || transport_ == nullptr) {
        return false;
    }
    transport_->close();
    on_disconnect(world, "net.drop_link");
    return true;
}

void NetClient::on_packet(World& world, const std::vector<std::uint8_t>& bytes) {
    stats_.bytes_received += bytes.size();
    const std::expected<ServerMessage, engine_net::WireError> message = decode_server_message(bytes);
    if (!message.has_value()) {
        ++undecodable_packets_;
        return;
    }
    if (const Welcome* welcome = std::get_if<Welcome>(&*message)) {
        if (phase_ != Phase::Connecting || welcome->nonce != config_.nonce) {
            return;
        }
        const std::uint64_t round_trip = steps_ - hello_first_sent_at_.value_or(steps_);
        round_trip_ = round_trip;
        const std::int64_t start = static_cast<std::int64_t>(welcome->tick + round_trip) + config_.margin_ticks;
        id_ = welcome->client_id;
        tick_ = static_cast<std::uint64_t>(std::max<std::int64_t>(start, 0));
        pending_inputs_.clear();
        reset_replication();
        pacing_ = ClientPacing{};
        latest_report_.reset();
        phase_ = Phase::Running;
        lost_at_step_.reset();
        next_attempt_step_.reset();
        world.resource<NetLocalClient>().client_id = id_;
        auto& state = world.resource<NetConnectionState>();
        state.link = NetLink::Joined;
        state.message.clear();
        ++state.joins;
    } else if (const State* state = std::get_if<State>(&*message)) {
        if (phase_ == Phase::Running) {
            ++stats_.states_received;
            unacknowledged_.acknowledge(state->inputs_received);
            add_state_chunk(world, *state);
        }
    } else if (const Timing* timing = std::get_if<Timing>(&*message)) {
        if (phase_ == Phase::Running) {
            stats_.input_wait_ticks = timing->report.slack;
            latest_report_ = timing->report;
        }
    } else {
        give_up(world, engine_netcore::goodbye_text(std::get<Goodbye>(*message).reason));
    }
}

void NetClient::receive(World& world) {
    if (transport_ == nullptr) {
        return;
    }
    for (const engine_net::ClientEvent& event : transport_->poll()) {
        if (std::holds_alternative<engine_net::ClientConnected>(event)) {
            connected_ = true;
        } else if (const auto* packet = std::get_if<engine_net::ClientPacket>(&event)) {
            on_packet(world, packet->bytes);
        } else {
            on_disconnect(world, std::get<engine_net::ClientDisconnected>(event).why.text);
        }
        // A Goodbye or a lost connection ends this transport: the rest of its events mean nothing.
        if (transport_ == nullptr) {
            return;
        }
    }
    if (phase_ == Phase::Running) {
        process_states(world);
        keep_pace(world);
    }
}

void NetClient::set_clock_speed(World& world, float speed) {
    auto& clock = world.resource<engine_api::VirtualTime>();
    // Pacing only asks for speeds between 0.5 and 1, which the clock takes.
    if (clock.speed() != speed) {
        if (const auto set = clock.set_speed(speed); !set) {
            engine_core::log_error(world, "net client: the clock speed could not be set");
        }
    }
}

// Does what the server's timing reports asked for: runs the missing ticks, jumps a hopeless gap, or slows the clock.
void NetClient::keep_pace(World& world) {
    if (latest_report_.has_value()) {
        pacing_.on_report(*latest_report_);
        latest_report_.reset();
    }
    set_clock_speed(world, pacing_.time_scale());
    const std::uint64_t jump = pacing_.jump();
    const std::uint64_t catch_up = pacing_.catch_up();
    if (jump == 0 && catch_up == 0) {
        return;
    }
    if (jump > 0) {
        // The lines queued for the next tick are kept: they were made after the join.
        tick_ += jump;
        history_.clear();
        ++stats_.resyncs;
    }
    for (std::uint64_t ran = 0; ran < catch_up && phase_ == Phase::Running; ++ran) {
        app_->run_fixed_tick(engine_api::TickKind::CatchUp);
        ++stats_.catch_up_ticks;
    }
    pacing_.adjusted(tick_);
}

void NetClient::reset_replication() {
    history_.clear();
    partial_states_.clear();
    pending_states_.clear();
    assembler_ = StateAssembler{};
    full_asked_at_.reset();
    if (app_ != nullptr) {
        app_->world().resource<engine_physics_app::PoseHistory>().clear();
    }
    view_.reset();
    view_step_ = 1.0;
    if (app_ != nullptr) {
        // A shot fired before the first new state is judged at the present, not before the outage.
        app_->world().resource<engine_api::NetViewTick>().view.reset();
    }
    removed_.clear();
}

void NetClient::add_state_chunk(World& world, const State& chunk) {
    if (chunk.chunks == 0 || chunk.chunk >= chunk.chunks || chunk.chunks > max_state_chunks) {
        ++undecodable_packets_;
        return;
    }
    auto& slots = partial_states_.try_emplace(chunk.tick, chunk.chunks).first->second;
    if (slots.size() != chunk.chunks) {
        ++undecodable_packets_;
        return;
    }
    slots[chunk.chunk] = chunk;
    // A tick whose chunks never all came is dropped once newer ones are far past it.
    while (partial_states_.size() > max_waiting_states) {
        partial_states_.erase(partial_states_.begin());
        ++stats_.states_discarded;
    }
    const auto found = partial_states_.find(chunk.tick);
    if (found == partial_states_.end() ||
        !std::ranges::all_of(found->second, [](const std::optional<State>& piece) { return piece.has_value(); })) {
        return;
    }
    EncodedState received;
    received.full = chunk.full;
    received.roster = chunk.roster;
    for (std::optional<State>& piece : found->second) {
        if (!piece.has_value()) {
            return;
        }
        std::ranges::move(piece->lists.bodies, std::back_inserter(received.lists.bodies));
        std::ranges::move(piece->lists.values, std::back_inserter(received.lists.values));
        std::ranges::move(piece->lists.removed, std::back_inserter(received.lists.removed));
        std::ranges::move(piece->lists.deferred, std::back_inserter(received.lists.deferred));
    }
    partial_states_.erase(found);
    std::optional<Assembled> assembled = assembler_.assemble(chunk.tick, received);
    if (!assembled.has_value()) {
        ++stats_.states_discarded;
    }
    const bool in_step = assembled.has_value() ? assembled->in_step : assembler_.has_baseline();
    if (!in_step && (!full_asked_at_.has_value() || steps_ - *full_asked_at_ >= full_request_retry_ticks)) {
        ++full_wanted_;
        ++stats_.full_requests;
        full_asked_at_ = steps_;
    }
    if (!assembled.has_value()) {
        return;
    }
    stats_.unusable_values += drop_unusable_values(world, assembled->state);
    record_poses(chunk.tick, assembled->state, assembled->stale);
    pending_states_.push_back({.tick = chunk.tick,
                               .input_tick = chunk.input_tick,
                               .state = std::move(assembled->state),
                               .stale = std::move(assembled->stale)});
}

// Only the newest state the client has reached is compared: each is whole, so it supersedes the older ones.
void NetClient::process_states(World& world) {
    std::ranges::stable_sort(pending_states_, {}, &PendingState::tick);
    const auto reached = std::ranges::upper_bound(pending_states_, tick_, {}, &PendingState::tick);
    std::optional<PendingState> newest;
    if (reached != pending_states_.begin()) {
        stats_.states_superseded += static_cast<std::uint64_t>(reached - pending_states_.begin()) - 1;
        newest = std::move(*(reached - 1));
        pending_states_.erase(pending_states_.begin(), reached);
    }
    if (pending_states_.size() > max_waiting_states) {
        const auto dropped = static_cast<std::ptrdiff_t>(pending_states_.size() - max_waiting_states);
        pending_states_.erase(pending_states_.begin(), pending_states_.begin() + dropped);
        stats_.states_discarded += static_cast<std::uint64_t>(dropped);
    }
    if (newest.has_value()) {
        stats_.stale_entities += newest->stale.size();
        receive_state(world, newest->tick, newest->input_tick, std::move(newest->state), newest->stale);
    }
}

void NetClient::receive_state(World& world, std::uint64_t server_tick, std::uint64_t input_tick, ReplicatedState server,
                              const std::set<std::string, std::less<>>& stale) {
    const std::set<std::string> awaited = awaited_spawns(world, input_tick, server);
    const auto entry = history_.find(server_tick);
    if (entry == history_.end()) {
        ++stats_.states_without_history;
        return;
    }
    keep_own_stale(server, entry->second.state, stale);
    std::set<std::string> driven = server_driven_names(server, entry->second.state);
    if (config_.takes_server_values) {
        for (const ReplicatedState* state : {&std::as_const(server), &std::as_const(entry->second.state)}) {
            for (const BodyState& body : state->bodies) {
                driven.insert(body.name);
            }
            for (const engine_api::NetValue& value : state->values) {
                driven.insert(value.entity);
            }
        }
    }
    // Neither side of the comparison has what only the server simulates or could not make yet.
    ReplicatedState predicted = entry->second.state;
    ReplicatedState listed = server;
    for (ReplicatedState* state : {&predicted, &listed}) {
        std::erase_if(state->bodies, [&driven](const BodyState& body) { return driven.contains(body.name); });
        std::erase_if(state->values,
                      [&driven](const engine_api::NetValue& value) { return driven.contains(value.entity); });
    }
    std::erase_if(predicted.values,
                  [&awaited](const engine_api::NetValue& value) { return awaited.contains(value.entity); });
    if (body_lists_match(predicted.bodies, listed.bodies) &&
        value_lists_match(world.init_resource<engine_api::NetStateRegistry>(), predicted.values, listed.values)) {
        ++stats_.states_matching;
        // Ticks before the confirmed one can never need a rollback again.
        history_.erase(history_.begin(), entry);
    } else {
        correct(world, server_tick, server, awaited);
    }
    apply_driven(world, server, driven, stale);
}

void NetClient::apply_driven(World& world, const ReplicatedState& server, const std::set<std::string>& driven,
                             const std::set<std::string, std::less<>>& stale) {
    std::set<std::string> fresh = driven;
    std::erase_if(fresh, [&stale](const std::string& name) { return stale.contains(name); });
    const Retired retired = config_.takes_server_values ? Retired::Replaced : Retired::KeptForRewind;
    for (const engine_api::Entity entity : apply_server_driven(world, server, fresh, retired)) {
        removed_.emplace_back(tick_, entity);
    }
}

void NetClient::correct(World& world, std::uint64_t server_tick, const ReplicatedState& server,
                        const std::set<std::string>& awaited) {
    std::vector<std::vector<std::string>> inputs;
    for (auto it = history_.upper_bound(server_tick); it != history_.end() && it->first <= tick_; ++it) {
        inputs.push_back(it->second.inputs);
    }
    const auto before = engine_core::poses_before_correction(world);
    HistoryEntry& entry = history_.at(server_tick);
    if (!entry.snapshot.has_value()) {
        return;  // a client that takes the server's values keeps none, and never finds a difference either
    }
    std::vector<engine_api::Entity> removed;
    removed.reserve(removed_.size());
    for (const auto& [tick, entity] : removed_) {
        removed.push_back(entity);
    }
    if (const auto restored = engine_physics_app::restore_physics(world, *entry.snapshot, removed);
        !restored.has_value()) {
        // Something was despawned directly: take the server's state as it is.
        ++stats_.refused_rollbacks;
        engine_core::log_error(world, std::format("net client: cannot rewind: {}", restored.error().message));
        history_.clear();
        apply_server_state(world, server, awaited);
        return;
    }
    ++stats_.corrections;
    apply_server_state(world, server, awaited);
    std::vector<std::string> own_lines = std::move(entry.inputs);
    history_.erase(history_.upper_bound(server_tick), history_.end());
    history_.erase(history_.begin(), history_.find(server_tick));
    history_.at(server_tick) = {
        .snapshot = engine_physics_app::capture_physics(world), .state = server, .inputs = std::move(own_lines)};
    tick_ = server_tick;
    replaying_ = true;
    world.resource<engine_api::NetReplaying>().replaying = true;
    // Modules keep queueing lines while ticks replay, but a replay runs the recorded inputs: set the lines of the
    // next real tick aside, or they pile up and go out as one oversized Input.
    auto& queue = world.resource<NetInputQueue>();
    const std::vector<std::string> queued = std::move(queue.lines);
    queue.lines.clear();
    for (std::vector<std::string>& lines : inputs) {
        replay_lines_ = std::move(lines);
        app_->run_fixed_tick(engine_api::TickKind::Replay);
        ++stats_.replayed_ticks;
        queue.lines.clear();
    }
    queue.lines = queued;
    world.resource<engine_api::NetReplaying>().replaying = false;
    replaying_ = false;
    replay_lines_.clear();
    engine_api::sync_net_poses(world);
    engine_core::absorb_correction(world, before);
}

void NetClient::record_poses(std::uint64_t tick, const ReplicatedState& state,
                             const std::set<std::string, std::less<>>& stale) {
    engine_physics_app::PastBodies past;
    for (const BodyState& body : state.bodies) {
        if (body.synced.syncs(engine_api::SyncedKind::Pose)) {
            past.insert_or_assign(body.name, engine_physics_app::PastBody{.description = body.description,
                                                                          .translation = body.translation,
                                                                          .rotation = body.rotation});
        }
    }
    for (const engine_api::NetValue& value : state.values) {
        if (value.id == engine_api::NetPose::net.id) {
            if (const auto pose = engine_api::decode_net_state<engine_api::NetPose>(value.data)) {
                past.try_emplace(value.entity,
                                 engine_physics_app::PastBody{
                                     .description = {}, .translation = pose->translation, .rotation = pose->rotation});
            }
        }
    }
    app_->world().resource<engine_physics_app::PoseHistory>().record(tick, std::move(past), pose_history_ticks, stale);
}

// The view time follows the clock, a little behind the newest state.
void NetClient::advance_view(World& world, double step) {
    const auto newest_tick = world.resource<engine_physics_app::PoseHistory>().newest();
    if (!newest_tick.has_value()) {
        return;
    }
    const auto newest = static_cast<double>(*newest_tick);
    const double wanted = std::max(newest - view_delay_ticks, 1.0);
    double next = wanted;
    if (view_.has_value() && std::fabs(*view_ + step - wanted) <= view_snap_ticks) {
        const double advanced = *view_ + step;
        next = advanced + ((wanted - advanced) * view_correction);
    }
    view_ = std::min(next, newest);
    view_step_ = step;
    world.init_resource<engine_api::NetViewTick>().view = view_;
}

// A frame is part of a client tick: the view has moved that part of its step further.
void NetClient::draw_past(World& world) const {
    auto& past = world.resource<engine_api::DrawnPast>();
    past.bodies.clear();
    past.recorded = false;
    if (!view_.has_value()) {
        return;
    }
    const double part = world.resource<const engine_api::FixedTime>().overstep_fraction();
    const auto& history = world.resource<engine_physics_app::PoseHistory>();
    past.recorded = history.newest().has_value();
    for (const auto& [name, body] : history.at(*view_ + (view_step_ * part))) {
        past.bodies.emplace(name, engine_api::DrawnPose{.translation = body.translation, .rotation = body.rotation});
    }
}

void NetClient::send_hello(World& world) {
    if (hello_first_sent_at_.has_value() && (steps_ - *hello_first_sent_at_) % hello_resend_ticks != 0) {
        return;
    }
    if (!hello_first_sent_at_.has_value()) {
        // The round trip is measured from the first Hello, so Hellos wait for the connection (a browser needs
        // seconds to open one).
        hello_first_sent_at_ = steps_;
    }
    const auto& identity = world.resource<NetClientIdentity>();
    const std::vector<std::uint8_t> bytes =
        encode_client_message(Hello{.nonce = config_.nonce,
                                    .token = identity.token.has_value() ? identity.token : config_.token,
                                    .resume_of = resume_of_});
    if (transport_->send(Channel::Unreliable, bytes) == engine_net::SendOutcome::Sent) {
        stats_.bytes_sent += bytes.size();
    }
}

void NetClient::run_lines(World& world, const std::vector<std::string>& lines) {
    world.resource<NetInputTick>().begin(tick_ + 1);
    for (const std::string& line : lines) {
        // The client predicts its own commands as if it were the sender.
        world.resource<NetCommandSender>().client_id = id_;
        const engine_api::CommandResult result = engine_api::run_command_line(world, line);
        world.resource<NetCommandSender>().client_id.reset();
        if (!result.has_value() && !replaying_) {
            rejected_lines_.push_back(std::format("`{}`: {}", line, result.error().message));
            if (rejected_lines_.size() > max_rejected_lines) {
                rejected_lines_.pop_front();
            }
        }
    }
    world.resource<NetInputTick>().begin(0);
}

void NetClient::before_tick(World& world) {
    if (replaying_) {
        world.init_resource<engine_api::NetSimulatedTick>().tick = tick_ + 1;
        run_lines(world, replay_lines_);
        return;
    }
    if (phase_ == Phase::Connecting) {
        if (lost_at_step_.has_value() && steps_ - *lost_at_step_ >= config_.reconnect_window_ticks) {
            give_up(world, "the connection to the server was lost and could not be made again");
        } else if (next_attempt_step_.has_value() && steps_ >= *next_attempt_step_) {
            next_attempt_step_.reset();
            ++stats_.reconnects;
            open_transport();
        }
    }
    if (phase_ == Phase::Connecting && transport_ != nullptr && world.resource<NetClientIdentity>().ready()) {
        transport_->start();
        if (connected_) {
            send_hello(world);
        }
    }
    ++steps_;
    if (phase_ != Phase::Running) {
        // Input made while not joined is dropped, also what modules queued: it would otherwise pile up and go out as
        // one oversized Input on joining.
        world.resource<NetInputQueue>().lines.clear();
        pending_inputs_.clear();
        return;
    }
    std::vector<std::string> lines = std::move(pending_inputs_);
    pending_inputs_.clear();
    auto& queue = world.resource<NetInputQueue>();
    std::ranges::move(queue.lines, std::back_inserter(lines));
    queue.lines.clear();
    world.init_resource<engine_api::NetSimulatedTick>().tick = tick_ + 1;
    run_lines(world, lines);
    current_inputs_ = std::move(lines);
}

void NetClient::after_tick(World& world) {
    if (phase_ != Phase::Running || transport_ == nullptr) {
        return;
    }
    // Replayed and catch-up ticks pass no new time on screen (a view moved by them made the other players leap).
    if (world.resource<engine_api::TickContext>().is_live()) {
        advance_view(world, 1.0 / static_cast<double>(pacing_.time_scale()));
    }
    // A predicting client holds exactly what the wire carries, and records what it needs to rewind.
    std::optional<engine_physics_app::PhysicsSnapshot> snapshot;
    if (!config_.takes_server_values) {
        snap_replicated_bodies(world);
    }
    ++tick_;
    if (!config_.takes_server_values) {
        snapshot = engine_physics_app::capture_physics(world);
    }
    history_.insert_or_assign(tick_, HistoryEntry{.snapshot = std::move(snapshot),
                                                  .state = read_replicated_state(world),
                                                  .inputs = replaying_ ? replay_lines_ : current_inputs_});
    while (history_.size() > history_ticks) {
        history_.erase(history_.begin());
    }
    // A removal older than every kept snapshot can no longer be rewound over.
    std::erase_if(removed_, [oldest = history_.begin()->first](const auto& one) { return one.first < oldest; });
    if (replaying_) {
        return;
    }
    // Kept and repeated until the server acknowledges it (input_resend.hpp).
    if (const auto kept = unacknowledged_.push(tick_, std::move(current_inputs_)); !kept.has_value()) {
        engine_core::log_error(world, std::format("net client: {}", kept.error()));
    }
    current_inputs_.clear();
    const std::uint64_t repeated_before = unacknowledged_.repeated_bytes();
    Input message = unacknowledged_.message(tick_);
    stats_.input_bytes_repeated += unacknowledged_.repeated_bytes() - repeated_before;
    message.full_wanted = full_wanted_;
    const std::vector<std::uint8_t> bytes = encode_client_message(message);
    if (transport_->send(Channel::Unreliable, bytes) == engine_net::SendOutcome::Sent) {
        stats_.bytes_sent += bytes.size();
    }
}

void install_client(engine_api::App& app, const ClientConfig& config, engine_net::ConnectClientTransport connect) {
    engine_api::add_net_contract(app);
    World& world = app.world();
    world.resource<NetInputQueue>().accepting = true;
    world.resource<NetConnectionState>().link = NetLink::Connecting;
    engine_core::remove_record_store(world);
    // The limit is far below the maximum, so setting it cannot fail.
    if (const auto set = world.resource<engine_api::VirtualTime>().set_max_frame_delta_ns(client_max_frame_ns); !set) {
        engine_core::log_error(world, "net client: the longest frame could not be raised");
    }
    app.insert_resource(NetClient(config, std::move(connect)));
    world.resource<NetClient>().set_app(app);
    world.init_resource<engine_api::DrawnPast>().fill = &client_drawn_past;
    world.init_resource<engine_api::NetViewTick>();
    world.init_resource<engine_api::NetSimulatedTick>();
    app.add_system(engine_api::Schedule::PreUpdate, engine_api::system_desc("net.client_receive", &client_receive));
    app.add_system(engine_api::Schedule::FixedFirst,
                   engine_api::system_desc("net.client_before_tick", &client_before_tick));
    app.add_system(engine_api::Schedule::FixedLast,
                   engine_api::system_desc("net.client_after_tick", &client_after_tick));
    engine_core::add_quit_hook(app, &close_on_quit);
}

}  // namespace retreat::engine_netcore
