// The network client, as a resource plus systems inside the simulation's own World (port of net/client.rs; no
// prediction history or correction yet, task N3):
// - "net.client_receive" (PreUpdate, outside the ticks so a replay can run from there): reads the transport;
// - "net.client_before_tick" (FixedFirst): connects, says hello, and runs the lines of this tick's input;
// - "net.client_after_tick" (FixedLast): counts the tick and sends the input.
//
// Join: Hello every hello_resend_ticks until the Welcome, then the client starts at
// welcome.tick + round trip + margin_ticks, where the server will be when its inputs arrive.
//
// Lost connections (decided 2026-12-13). The server says why when IT ends a connection (Goodbye): then the client
// stays out (NetLink::Lost). A joined connection that dies without one (a network outage: WebRTC ends it about 30 s
// after its last answered check) is reconnected with the same identity token for reconnect_window_ticks, one attempt
// every reconnect_retry_ticks; an attempt that connects and is then closed before its Welcome ends it. Inputs not
// yet acknowledged are dropped (the server cannot tell their numbering from the old connection's). A client that
// never joined does not retry. The state is in NetConnectionState.
#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_net/transport.hpp"
#include "retreat_engine_netcore/input_resend.hpp"

namespace retreat::engine_netcore {

inline constexpr std::uint64_t hello_resend_ticks = 16;
// The longest frame a client simulates in full: a client that ticks slower than the server falls behind it.
inline constexpr std::int64_t client_max_frame_ns = 1'000'000'000;

struct ClientConfig {
    // Ticks added to the measured round trip when choosing how far ahead of the server to run.
    std::int64_t margin_ticks = 2;
    // Identifies this client's hello (the server echoes it).
    std::uint64_t nonce = 0;
    // Sent in the hello when the game sets no NetClientIdentity token.
    std::optional<std::string> token;
    std::uint64_t reconnect_window_ticks = 3840;  // one minute
    std::uint64_t reconnect_retry_ticks = 128;
};

struct ClientStats {
    std::uint64_t states_received = 0;
    std::uint64_t bytes_received = 0;
    std::uint64_t bytes_sent = 0;
    std::uint64_t reconnects = 0;  // connections opened after a lost one
};

class NetClient {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    NetClient(ClientConfig config, engine_net::ConnectClientTransport connect);

    [[nodiscard]] std::uint32_t id() const {
        return id_;
    }
    [[nodiscard]] bool joined() const {
        return phase_ == Phase::Running;
    }
    // The tick this client has simulated up to (it runs ahead of the server).
    [[nodiscard]] std::uint64_t tick() const {
        return tick_;
    }
    [[nodiscard]] const ClientStats& stats() const {
        return stats_;
    }
    [[nodiscard]] std::optional<std::uint64_t> measured_round_trip() const {
        return round_trip_;
    }
    [[nodiscard]] std::uint64_t undecodable_packets() const {
        return undecodable_packets_;
    }
    [[nodiscard]] std::size_t unacknowledged_inputs() const {
        return unacknowledged_.size();
    }
    // Lines that failed on this client (at most 256 are kept).
    [[nodiscard]] const std::deque<std::string>& rejected_lines() const {
        return rejected_lines_;
    }

    // Queues a line the player makes: it runs at the start of the next tick and is sent to the server. Lines queued
    // while not joined are dropped.
    void queue_input(std::string line) {
        pending_inputs_.push_back(std::move(line));
    }

    // Closes the connection so the server hears the leave at once (`quit`). No reconnect follows.
    void close(engine_api::World& world);

    // Cuts a joined connection as a network drop would, so the client reconnects (`net.drop_link`). False when it
    // is not joined.
    [[nodiscard]] bool drop_link(engine_api::World& world);

    // The three systems.
    void receive(engine_api::World& world);
    void before_tick(engine_api::World& world);
    void after_tick(engine_api::World& world);

private:
    enum class Phase : std::uint8_t { Connecting, Running, Over };

    void open_transport();
    void on_disconnect(engine_api::World& world, const std::string& why);
    void on_packet(engine_api::World& world, const std::vector<std::uint8_t>& bytes);
    void reconnect_later(std::uint64_t at_step);
    void give_up(engine_api::World& world, std::string why);
    void send_hello(engine_api::World& world);

    ClientConfig config_;
    engine_net::ConnectClientTransport connect_;
    std::unique_ptr<engine_net::ClientTransport> transport_;
    Phase phase_ = Phase::Connecting;
    std::uint32_t id_ = 0;
    std::uint64_t tick_ = 0;
    std::uint64_t steps_ = 0;  // ticks seen: the clock before the client has a tick of its own
    bool connected_ = false;   // this attempt's transport reported Connected
    std::optional<std::uint64_t> hello_first_sent_at_;
    std::optional<std::uint64_t> round_trip_;
    // Set while reconnecting: when the old connection was lost, and when to open the next attempt.
    std::optional<std::uint64_t> lost_at_step_;
    std::optional<std::uint64_t> next_attempt_step_;
    std::optional<std::uint32_t> resume_of_;
    std::uint64_t undecodable_packets_ = 0;
    UnacknowledgedInputs unacknowledged_;
    std::vector<std::string> pending_inputs_;
    std::vector<std::string> current_inputs_;
    std::deque<std::string> rejected_lines_;
    ClientStats stats_;
};

// Adds the client to `app`: the net contract, the NetClient resource and its systems, closes the connection on
// `quit`, removes the record store (a client decides nothing that is saved) and raises the longest frame to 1 s.
// `connect` is called for the first connection and again for each reconnect. Set NetClientIdentity before this
// when the game waits for a login token.
void install_client(engine_api::App& app, const ClientConfig& config, engine_net::ConnectClientTransport connect);

}  // namespace retreat::engine_netcore
