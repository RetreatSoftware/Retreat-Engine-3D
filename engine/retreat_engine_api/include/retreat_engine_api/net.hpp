// What gameplay modules see of networking: who sent a command, who joined or left, which commands a client may send
// and where a client's inputs go. The engine does the rest (retreat_engine_netcore). add_net_contract() registers
// all of it; the engine calls it, and so does a module's test that needs these resources.
//
// Joins and leaves are TickMessages resources: a module system in FixedUpdate reads, say,
// `world.resource<TickMessages<NetClientJoined>>().read()`, which holds what happened up to this tick's start.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/tick_messages.hpp"

namespace retreat::engine_api {

// The system set (FixedFirst) in which the server receives and runs the due inputs; the join and leave messages are
// published after it.
inline constexpr const char* net_receive_set = "net.receive_systems";

// While a command runs, which client ran it: a command a client sent, or one the local client runs for itself.
// Empty for single player and scripts.
struct NetCommandSender {
    std::optional<std::uint32_t> client_id;
};

// Written by the server: a client finished the handshake.
struct NetClientJoined {
    std::uint32_t client_id = 0;
};
// Written by the server: a client's connection ended.
struct NetClientLeft {
    std::uint32_t client_id = 0;
};
// The player of `previous_client_id` joined again as `client_id`, published in the same tick as that join. When the
// older connection was still open (a second login), its NetClientLeft is in this tick too: a module that keeps the
// player's entity reads this before acting on the leave.
struct NetClientRejoined {
    std::uint32_t client_id = 0;
    std::uint32_t previous_client_id = 0;
};

// Most bytes of an identity token (a server refuses longer ones).
inline constexpr std::size_t max_identity_token_bytes = 512;

// On a client: the token its hello carries. With wait_for_token the client says hello only once `token` is set, so a
// game can show a login screen first. Changing it after the join has no effect.
struct NetClientIdentity {
    bool wait_for_token = false;
    std::optional<std::string> token;

    [[nodiscard]] bool ready() const {
        return !wait_for_token || token.has_value();
    }
};

// On a client, its own client id once joined. It changes when the client reconnects (see NetConnectionState).
struct NetLocalClient {
    std::optional<std::uint32_t> client_id;
};

// True while a client replays past ticks after a correction: one-shot effects (sounds) skip those.
struct NetReplaying {
    bool replaying = false;
};

// The input tick of the client whose input is running (the same on the server and that client).
struct NetInputTick {
    std::uint64_t tick = 0;          // 0 outside an input
    std::uint32_t spawned = 0;       // predicted spawns made by this input so far
    std::uint64_t local_spawns = 0;  // spawns outside any input (single player, server scripts)

    // The engine starts (or with 0 ends) running one input's lines.
    void begin(std::uint64_t input_tick) {
        tick = input_tick;
        spawned = 0;
    }
};

enum class NetLink : std::uint8_t {
    Offline,     // not a network client
    Connecting,  // not welcomed yet
    Joined,
    Reconnecting,  // the connection dropped; the client is joining again
    Lost,          // the client gave up or the server ended it; `message` says why
};

// On a client. `joins` counts the welcomes, so state kept from before a reconnect is dropped when it changes.
struct NetConnectionState {
    NetLink link = NetLink::Offline;
    std::uint32_t joins = 0;
    std::string message;
};

// Command ids a server runs for clients.
struct NetAllowedCommands {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
    std::set<std::string, std::less<>> ids;
};

struct NetIdentityRequest {
    // The server's id for this connection (never chosen by the client).
    std::uint32_t connection_id = 0;
    // What the client put in its hello. A claim until the check has verified it.
    std::optional<std::string> token;
    // The client id a reconnecting client says it had (Hello::resume_of). Also a claim.
    std::optional<std::uint32_t> resume_of = std::nullopt;
    // Hello::nonce: random per client process and kept across its reconnects, so it proves who resumes.
    std::uint64_t nonce = 0;
};

enum class NetIdentityVerdict : std::uint8_t {
    Allow,    // let in as `player_id`
    Deny,     // disconnect; `reason` is logged and counted, never sent
    Pending,  // a backend has not answered: asked again at the client's next hello; the join timeout bounds it
};

struct NetIdentityDecision {
    NetIdentityVerdict verdict = NetIdentityVerdict::Deny;
    std::string player_id;
    std::string reason;

    [[nodiscard]] static NetIdentityDecision allow(std::string player_id);
    [[nodiscard]] static NetIdentityDecision deny(std::string reason);
    [[nodiscard]] static NetIdentityDecision pending();
};

// Decides who may join a server and which stable player id they get. Runs on the simulation thread, so it must not
// block: a check that needs a slow backend starts the request and answers Pending until the reply is there.
class NetIdentityCheck {
public:
    NetIdentityCheck() = default;
    NetIdentityCheck(const NetIdentityCheck&) = delete;
    NetIdentityCheck& operator=(const NetIdentityCheck&) = delete;
    NetIdentityCheck(NetIdentityCheck&&) = delete;
    NetIdentityCheck& operator=(NetIdentityCheck&&) = delete;
    virtual ~NetIdentityCheck() = default;

    [[nodiscard]] virtual NetIdentityDecision check(const NetIdentityRequest& request) = 0;
    // The server forgot the connection: drop anything kept for it.
    virtual void forget(std::uint32_t /*connection_id*/) {}
};

// The default check: everyone is allowed, as `guest-<connection id>`.
class AcceptEveryone final : public NetIdentityCheck {
public:
    [[nodiscard]] NetIdentityDecision check(const NetIdentityRequest& request) override;
};

// The server's identity check (a resource).
struct NetIdentity {
    std::unique_ptr<NetIdentityCheck> check = std::make_unique<AcceptEveryone>();
};

// The player id of every joined client, by client id (server only).
struct NetPlayerIds {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
    std::map<std::uint32_t, std::string> by_client;

    [[nodiscard]] std::optional<std::string_view> player_of(std::uint32_t client_id) const;
    [[nodiscard]] std::optional<std::uint32_t> client_of(std::string_view player_id) const;
};

// Command lines a client module sends as the player's input this tick. push() drops them unless the app is a network
// client, so a single-player game does not collect lines nobody will run.
struct NetInputQueue {
    std::vector<std::string> lines;
    bool accepting = false;

    void push(std::string line) {
        if (accepting) {
            lines.push_back(std::move(line));
        }
    }
};

// Which parts of a **dynamic** PhysicsBody the server replicates to clients (fixed bodies never move and are never
// sent). The engine gives a body without one `Replicated::full()`; `local_only()` keeps a body on its machine: never
// sent, corrected or removed. Declare the same list on the server and on every client.
enum class SyncedKind : std::uint8_t { Pose, Velocity, Sleeping };

struct Replicated {
    bool pose = true;
    bool velocity = true;
    bool sleeping = true;

    [[nodiscard]] static Replicated full() {
        return {};
    }
    [[nodiscard]] static Replicated local_only() {
        return Replicated{.pose = false, .velocity = false, .sleeping = false};
    }
    [[nodiscard]] static Replicated of(std::initializer_list<SyncedKind> kinds);
    [[nodiscard]] bool syncs(SyncedKind kind) const {
        return kind == SyncedKind::Pose ? pose : (kind == SyncedKind::Velocity ? velocity : sleeping);
    }
    [[nodiscard]] bool is_replicated() const {
        return pose || velocity || sleeping;
    }
    [[nodiscard]] bool operator==(const Replicated&) const = default;
};

// Registers the resources above and the publication of the join and leave messages. Safe to call more than once.
void add_net_contract(App& app);

// Lets clients send the command `id` to a server of this app.
void allow_client_command(App& app, std::string_view id);

}  // namespace retreat::engine_api
