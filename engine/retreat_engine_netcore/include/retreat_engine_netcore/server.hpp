// The authoritative server, as a resource plus two systems inside the simulation's own World (port of
// net/server.rs): "net.server_before_tick" (FixedFirst, in net_receive_set) reads the transport, answers hellos and
// runs the command lines due this tick; "net.server_after_tick" (FixedLast) counts the tick and broadcasts.
//
// Join: a Hello is checked by the contract's NetIdentity once per connection (again while Pending) and answered by a
// Welcome. One connection per player id: a new one closes the older one. Nothing a client sends can fail the
// server: every refusal is counted in ServerStats (limits.hpp).
//
// A connection the server ends is told why (Goodbye, reliable) and closed goodbye_delay_ticks later; from the
// Goodbye on it is forgotten: its packets are ignored and modules have heard NetClientLeft.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_net/transport.hpp"
#include "retreat_engine_netcore/input_resend.hpp"
#include "retreat_engine_netcore/limits.hpp"
#include "retreat_engine_netcore/state_delta.hpp"
#include "retreat_engine_netcore/tick_pacing.hpp"
#include "retreat_engine_netcore/tick_time.hpp"

namespace retreat::engine_netcore {

struct ServerConfig {
    // Command ids clients may run, added to the contract's NetAllowedCommands.
    std::vector<std::string> allowed_commands;
    // Ticks between state broadcasts (1 = every tick).
    std::uint64_t state_interval_ticks = 2;
    ServerLimits limits;
    // Ticks between a Goodbye and the close, so the Goodbye is sent first.
    std::uint64_t goodbye_delay_ticks = 32;
    // Bytes of state one broadcast sends a client beyond what must arrive (state_delta.hpp).
    std::size_t send_budget_bytes = default_send_budget_bytes;
};

// What the broadcasts did, added over every client.
struct SendStats {
    std::uint64_t broadcasts = 0;
    std::uint64_t full_states = 0;
    std::uint64_t over_budget = 0;  // broadcasts over the budget: more had to arrive
    std::uint64_t held_back = 0;    // entities left for a later broadcast
    std::uint64_t payload_bytes = 0;
    // Items encoded to measure and hash them: what broadcasts prepare once and list, never what clients only see.
    std::uint64_t encodes = 0;
};

// How often the server refused something. Every counter only grows.
struct ServerStats {
    std::uint64_t datagrams_muted = 0;
    std::uint64_t datagrams_too_large = 0;
    std::uint64_t datagrams_rate_limited = 0;
    // Packets on the reliable channel, which a client never uses.
    std::uint64_t datagrams_wrong_channel = 0;
    std::uint64_t inputs_rate_limited = 0;
    std::uint64_t inputs_bad_shape = 0;
    std::uint64_t inputs_bad_tick = 0;
    // Dropped, no violation.
    std::uint64_t inputs_too_old = 0;
    // Inputs a later tick's message carried: their own was lost or is late.
    std::uint64_t inputs_recovered = 0;
    std::uint64_t tokens_too_long = 0;
    std::uint64_t connections_muted = 0;
    std::uint64_t connections_kicked = 0;
    std::uint64_t connections_refused_full = 0;
    std::uint64_t join_timeouts = 0;
    std::uint64_t identity_denied = 0;
    // No refusal.
    std::uint64_t identity_pending = 0;
    // Older connections closed because the same player joined again, and reconnects refused because another
    // connection had joined as their player since (no refusals).
    std::uint64_t connections_replaced = 0;
    std::uint64_t bytes_received = 0;
    std::uint64_t bytes_sent = 0;
    // Module values too large to send (max_module_state_bytes); no refusal of a client.
    std::uint64_t oversized_values = 0;

    // Every refusal counter that is not zero, as `name=count, ...`; `none` when all are.
    [[nodiscard]] std::string refusal_breakdown() const;
    // Every refusal added up: what `assert.net_refusals_at_most` checks.
    [[nodiscard]] std::uint64_t refusals() const;
};

class NetServer {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    NetServer(const ServerConfig& config, std::unique_ptr<engine_net::ServerTransport> transport);

    [[nodiscard]] std::uint64_t tick() const {
        return tick_;
    }
    [[nodiscard]] std::size_t client_count() const;
    [[nodiscard]] std::size_t connection_count() const {
        return connections_.size();
    }
    [[nodiscard]] const ServerStats& stats() const {
        return stats_;
    }
    [[nodiscard]] const SendStats& send_stats() const {
        return send_stats_;
    }
    [[nodiscard]] std::uint64_t late_inputs() const {
        return late_inputs_;
    }
    [[nodiscard]] std::uint64_t undecodable_packets() const {
        return undecodable_packets_;
    }
    // How long the ticks take.
    [[nodiscard]] const TickTimes& tick_times() const {
        return tick_times_;
    }
    // The newest lines refused (not allowed, or the command failed), at most 256.
    [[nodiscard]] const std::deque<std::string>& rejected_lines() const {
        return rejected_lines_;
    }

    // The two systems.
    void before_tick(engine_api::World& world);
    void after_tick(engine_api::World& world);

private:
    struct Connection {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
        ConnectionGuard guard;
        std::uint64_t connected_at = 0;
        std::uint32_t mutes_counted = 0;
        std::uint64_t spread_end = 0;  // the tick of the last late input scheduled for it
        std::uint64_t ran_input = 0;   // the highest input tick run, sent back with every state
        ReceivedInputs received;
        InputWindow timing;  // how early its inputs arrived since the last timing report
        bool joined = false;
        DeltaEncoder encoder;
        std::vector<std::string> seen;  // the zoned entities it was last sent, sorted (interest hysteresis)
        std::uint64_t full_served = 0;  // the newest full-state request answered
    };
    struct BufferedInput {
        std::uint32_t client_id = 0;
        std::uint64_t tick = 0;
        std::vector<std::string> lines;
    };
    struct Closing {
        engine_net::ConnectionId id = 0;
        std::uint64_t at_tick = 0;
    };

    void broadcast(engine_api::World& world);
    void send_timing_reports();
    void send(engine_net::ConnectionId to, engine_net::Channel channel, const ServerMessage& message);
    void forget(engine_api::World& world, engine_net::ConnectionId id);
    void drop(engine_api::World& world, engine_net::ConnectionId id, GoodbyeReason reason);
    // Counts the guard's verdict and drops an offender; true when the datagram or input may be used.
    [[nodiscard]] bool apply(engine_api::World& world, engine_net::ConnectionId id, Verdict verdict);
    void refuse_content(engine_api::World& world, engine_net::ConnectionId id, std::uint64_t now, Refusal refusal);
    void handle_packet(engine_api::World& world, std::uint64_t next, const engine_net::ServerPacket& packet);
    void handle_hello(engine_api::World& world, std::uint64_t next, engine_net::ConnectionId from, const Hello& hello);
    void handle_input(engine_api::World& world, std::uint64_t next, engine_net::ConnectionId from, Input input);
    void run_line(engine_api::World& world, std::uint32_t client_id, const std::string& line);
    void reject_line(std::string text);

    std::unique_ptr<engine_net::ServerTransport> transport_;
    ServerLimits limits_;
    std::uint64_t state_interval_ = 2;
    std::uint64_t goodbye_delay_ = 32;
    std::size_t send_budget_ = default_send_budget_bytes;
    SendStats send_stats_;
    TickTimes tick_times_;
    std::uint64_t tick_ = 0;
    std::map<engine_net::ConnectionId, Connection> connections_;
    std::map<std::uint64_t, std::vector<BufferedInput>> buffered_;  // by the tick they run on
    // Each player id's latest client id in this server's life.
    std::map<std::string, std::uint32_t, std::less<>> player_clients_;
    std::vector<Closing> closing_;
    ServerStats stats_;
    std::uint64_t late_inputs_ = 0;
    std::uint64_t undecodable_packets_ = 0;
    std::deque<std::string> rejected_lines_;
};

// Adds the server to `app`: the net contract, the NetServer resource and its two systems.
void install_server(engine_api::App& app, const ServerConfig& config,
                    std::unique_ptr<engine_net::ServerTransport> transport);

}  // namespace retreat::engine_netcore
