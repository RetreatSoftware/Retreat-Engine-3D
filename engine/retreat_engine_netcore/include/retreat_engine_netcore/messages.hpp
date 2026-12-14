// The messages between a client and the server (task N2), over the wire format of retreat_engine_net: the version
// byte, a tag byte, then the fields. A State broadcast may take several messages (chunk of chunks).
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "retreat_engine_net/wire.hpp"
#include "retreat_engine_netcore/state_delta.hpp"
#include "retreat_engine_netcore/tick_pacing.hpp"

namespace retreat::engine_netcore {

// One tick's command lines, numbered so the server runs each once and in order.
struct InputEntry {
    std::uint64_t seq = 0;
    std::uint64_t tick = 0;
    std::vector<std::string> lines;

    bool operator==(const InputEntry&) const = default;
};

// The client's join request, repeated until welcomed.
struct Hello {
    std::uint64_t nonce = 0;
    std::optional<std::string> token;
    // Set by a client that reconnects: the client id it had. A reconnect never takes over a connection that
    // joined as the same player after it (a second login stays).
    std::optional<std::uint32_t> resume_of;

    bool operator==(const Hello&) const = default;
};

// Sent every client tick: the tick (timing), the newest input number and a run of unacknowledged inputs.
struct Input {
    std::uint64_t tick = 0;
    std::uint64_t newest = 0;
    std::vector<InputEntry> entries;
    // Raised by a client out of step; the server answers each new value with one full state.
    std::uint64_t full_wanted = 0;

    bool operator==(const Input&) const = default;
};

struct Welcome {
    std::uint64_t nonce = 0;
    std::uint32_t client_id = 0;
    std::uint64_t tick = 0;

    bool operator==(const Welcome&) const = default;
};

struct State {
    std::uint64_t tick = 0;
    // The highest input tick of this client the server has run.
    std::uint64_t input_tick = 0;
    // Every input up to this number is in the server's hands.
    std::uint64_t inputs_received = 0;
    bool full = false;
    std::uint32_t roster = 0;
    std::uint32_t chunk = 0;
    std::uint32_t chunks = 1;
    StateLists lists{};
};

// Why the server is about to close a connection. A client told this never reconnects by itself. Only the reason
// crosses the wire, never the identity check's text.
enum class GoodbyeReason : std::uint8_t {
    Replaced = 1,     // another connection joined as the same player
    Kicked = 2,       // repeated violations of the server's limits
    Denied = 3,       // the identity check refused
    ServerFull = 4,   // max_connections are open
    JoinTimeout = 5,  // no accepted hello in time
};

[[nodiscard]] const char* goodbye_text(GoodbyeReason reason);

// Sent on the reliable channel; the server closes the connection a little later, so it gets there.
struct Goodbye {
    GoodbyeReason reason = GoodbyeReason::Kicked;

    bool operator==(const Goodbye&) const = default;
};

// How early the client's inputs arrived since the last report (tick_pacing.hpp).
struct Timing {
    TimingReport report;

    bool operator==(const Timing&) const = default;
};

using ClientMessage = std::variant<Hello, Input>;
using ServerMessage = std::variant<Welcome, State, Goodbye, Timing>;

// Bounds a decoder accepts, far above the server's limits (which judge content): they only stop damaged bytes from
// allocating.
inline constexpr std::size_t max_decoded_token_bytes = 4096;
inline constexpr std::size_t max_decoded_line_bytes = std::size_t{64} * 1024;

[[nodiscard]] std::vector<std::uint8_t> encode_client_message(const ClientMessage& message);
[[nodiscard]] std::vector<std::uint8_t> encode_server_message(const ServerMessage& message);
[[nodiscard]] std::expected<ClientMessage, engine_net::WireError> decode_client_message(
    std::span<const std::uint8_t> bytes);
[[nodiscard]] std::expected<ServerMessage, engine_net::WireError> decode_server_message(
    std::span<const std::uint8_t> bytes);

// Encoded size of one entry on its own (a list's items are written one after another).
[[nodiscard]] std::size_t encoded_entry_bytes(const InputEntry& entry);

}  // namespace retreat::engine_netcore
