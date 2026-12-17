// The network client, as a resource plus systems inside the simulation's own World (port of net/client.rs):
// - "net.client_receive" (PreUpdate, outside the ticks so a replay can run from there): reads the transport;
// - "net.client_before_tick" (FixedFirst): connects, says hello, and runs the lines of this tick's input;
// - "net.client_after_tick" (FixedLast): counts the tick, records its history and sends the input.
//
// Prediction: a tick's commands run at once, and a snapshot and the replicated state of every tick are kept
// (history_ticks). The newest server state the client has reached is compared with the history; a difference
// restores that tick, applies the server's state and replays the recorded inputs (TickKind::Replay, NetReplaying),
// and render smoothing hides the jump. A restore that is refused (something was despawned directly) takes the
// server's state as it is. The app needs the physics app.
//
// Pacing (tick_pacing.hpp): after the states of a frame the client does what the server's newest timing report asks:
// runs the missing ticks (TickKind::CatchUp: live, they send inputs), jumps a hopeless gap, or slows VirtualTime.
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
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_net/transport.hpp"
#include "retreat_engine_netcore/input_resend.hpp"
#include "retreat_engine_netcore/messages.hpp"
#include "retreat_engine_netcore/state_delta.hpp"
#include "retreat_engine_physics_app/snapshot.hpp"

namespace retreat::engine_netcore {

inline constexpr std::uint64_t hello_resend_ticks = 16;
// The longest frame a client simulates in full: a client that ticks slower than the server falls behind it.
inline constexpr std::int64_t client_max_frame_ns = 1'000'000'000;

// Ticks of history a client keeps: the most it can rewind.
inline constexpr std::uint64_t history_ticks = 512;
// Whole states a client far behind keeps waiting for its clock.
inline constexpr std::size_t max_waiting_states = 64;
// How long a client out of step waits before asking for a full state again.
inline constexpr std::uint64_t full_request_retry_ticks = 32;

struct ClientConfig {
    // Ticks added to the measured round trip when choosing how far ahead of the server to run.
    std::int64_t margin_ticks = 2;
    // Identifies this client's hello (the server echoes it).
    std::uint64_t nonce = 0;
    // Sent in the hello when the game sets no NetClientIdentity token.
    std::optional<std::string> token;
    std::uint64_t reconnect_window_ticks = 3840;  // one minute
    std::uint64_t reconnect_retry_ticks = 128;
    // Do not predict: take every value the server sends as it comes, as for server-driven entities. Nothing is
    // compared, rewound or replayed, and no physics snapshot is kept (bot clients, `--bots`: 32 predicting clients
    // on one PC replayed several ticks on every correction and fell far behind real time).
    bool takes_server_values = false;
};

struct ClientStats {
    std::uint64_t states_received = 0;
    std::uint64_t bytes_received = 0;
    std::uint64_t bytes_sent = 0;
    // Of bytes_sent, input entries carried again while their acknowledgement was awaited (input_resend.hpp).
    std::uint64_t input_bytes_repeated = 0;
    std::uint64_t reconnects = 0;  // connections opened after a lost one
    std::uint64_t states_matching = 0;
    std::uint64_t corrections = 0;
    std::uint64_t replayed_ticks = 0;
    std::uint64_t states_without_history = 0;
    std::uint64_t states_superseded = 0;
    std::uint64_t states_discarded = 0;
    std::uint64_t refused_rollbacks = 0;
    std::uint64_t unusable_values = 0;
    std::uint64_t full_requests = 0;
    std::uint64_t stale_entities = 0;  // held back by the server's budget in a state that was used
    std::uint64_t catch_up_ticks = 0;  // extra ticks run because inputs were late
    std::uint64_t resyncs = 0;         // tick number jumps of a hopelessly late client
    // The server's newest report: how long this client's inputs wait there (negative: late).
    std::optional<std::int64_t> input_wait_ticks;
};

class NetClient {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    NetClient(ClientConfig config, engine_net::ConnectClientTransport connect);
    // ClientConfig::takes_server_values for a client already installed (the harness); before it joins.
    void take_server_values() {
        config_.takes_server_values = true;
    }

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
    [[nodiscard]] const ClientPacing& pacing() const {
        return pacing_;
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
    // Set by install_client: replays run ticks of the app that owns this resource.
    void set_app(engine_api::App& app) {
        app_ = &app;
    }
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
    void add_state_chunk(engine_api::World& world, const State& chunk);
    void process_states(engine_api::World& world);
    void keep_pace(engine_api::World& world);
    static void set_clock_speed(engine_api::World& world, float speed);
    void receive_state(engine_api::World& world, std::uint64_t server_tick, std::uint64_t input_tick,
                       ReplicatedState server, const std::set<std::string, std::less<>>& stale);
    void apply_driven(engine_api::World& world, const ReplicatedState& server, const std::set<std::string>& driven,
                      const std::set<std::string, std::less<>>& stale);
    void correct(engine_api::World& world, std::uint64_t server_tick, const ReplicatedState& server,
                 const std::set<std::string>& awaited);
    void record_poses(std::uint64_t tick, const ReplicatedState& state,
                      const std::set<std::string, std::less<>>& stale);
    // `step`: server ticks that pass per client tick (above 1 while the clock is slowed).
    void advance_view(engine_api::World& world, double step);

public:
    // The system `net.client_drawn_past`: where remote entities are drawn this frame (DrawnPast).
    void draw_past(engine_api::World& world) const;

private:
    void run_lines(engine_api::World& world, const std::vector<std::string>& lines);
    void reset_replication();

    struct HistoryEntry {
        std::optional<engine_physics_app::PhysicsSnapshot> snapshot;
        ReplicatedState state;
        std::vector<std::string> inputs;
    };
    struct PendingState {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
        std::uint64_t tick = 0;
        std::uint64_t input_tick = 0;
        ReplicatedState state;
        std::set<std::string, std::less<>> stale;
    };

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
    engine_api::App* app_ = nullptr;  // owns the World that owns this resource
    std::map<std::uint64_t, HistoryEntry> history_;
    std::map<std::uint64_t, std::vector<std::optional<State>>> partial_states_;
    std::vector<PendingState> pending_states_;
    StateAssembler assembler_;
    std::uint64_t full_wanted_ = 0;
    std::optional<std::uint64_t> full_asked_at_;
    bool replaying_ = false;
    std::vector<std::string> replay_lines_;
    ClientPacing pacing_;
    std::optional<TimingReport> latest_report_;
    // The server tick other players are drawn at, and the server ticks it moves per client tick.
    // Entities despawned outside a rewind, with the tick: snapshots up to it still hold them.
    std::vector<std::pair<std::uint64_t, engine_api::Entity>> removed_;
    std::optional<double> view_;
    double view_step_ = 1.0;
};

// Adds the client to `app`: the net contract, the NetClient resource and its systems, closes the connection on
// `quit`, removes the record store (a client decides nothing that is saved) and raises the longest frame to 1 s.
// `connect` is called for the first connection and again for each reconnect. Set NetClientIdentity before this
// when the game waits for a login token.
void install_client(engine_api::App& app, const ClientConfig& config, engine_net::ConnectClientTransport connect);

}  // namespace retreat::engine_netcore
