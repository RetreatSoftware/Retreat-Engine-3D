// The transport interface: how encoded messages travel between a game server and its clients. Port of the Rust
// `net/transport.rs`, with two channels instead of one. Both sides are non-blocking: `poll` returns what arrived
// since the last call and never waits, so the game loop drives a transport (also in the single-threaded browser).
//
// Implementations: LoopbackNetwork (loopback.hpp, in one process over simulated links, for tests and the harness)
// and WebRTC data channels (webrtc_server.hpp, webrtc_client.hpp).
//
// Which message goes where: the protocol ported from Rust carries its own reliability (repeated Hello, the input
// resend sweep, state repair), so ALL of it travels on Channel::Unreliable. Channel::Reliable is for messages that
// have no repair of their own; a reliable message can be seconds late under loss and blocks the ones behind it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace retreat::engine_net {

// Identifies one client connection on the server. Never reused while the server lives.
using ConnectionId = std::uint32_t;

enum class Channel : std::uint8_t {
    // Unordered; a message not delivered within 100 ms is given up. May still arrive late or out of order (a real
    // channel empties its backlog after an outage), so the receiver drops what is older than it has applied.
    Unreliable,
    // Ordered and never lost.
    Reliable,
};

// The largest message of each channel, the one source of truth for encoders' budgets. 1150 bytes stays in one
// SCTP packet in libdatachannel and in browsers: a fragmented unreliable message is lost if any fragment is
// (spike N). A state payload budget of 1100 bytes leaves 50 for the message header.
inline constexpr std::size_t max_unreliable_message_bytes = 1150;
inline constexpr std::size_t max_reliable_message_bytes = std::size_t{64} * 1024;

[[nodiscard]] constexpr std::size_t max_message_bytes(Channel channel) {
    return channel == Channel::Unreliable ? max_unreliable_message_bytes : max_reliable_message_bytes;
}

// The data channels' labels; both sides know the channels by them.
[[nodiscard]] constexpr const char* channel_label(Channel channel) {
    return channel == Channel::Unreliable ? "unreliable" : "reliable";
}

// Why a connection ended, for counters; the text beside it is for people.
enum class CloseReason : std::uint8_t {
    Closed,    // the other side closed it
    TimedOut,  // nothing heard for the idle timeout
    Failed,    // it could not be made, or the network gave up
    Protocol,  // the other side broke a transport rule (an oversized or unread reliable message)
};

struct Disconnect {
    CloseReason reason = CloseReason::Closed;
    std::string text;
};

struct ServerConnected {
    ConnectionId connection = 0;
};
struct ServerDisconnected {
    ConnectionId connection = 0;
    Disconnect why;
};
struct ServerPacket {
    ConnectionId from = 0;
    Channel channel = Channel::Unreliable;
    std::vector<std::uint8_t> bytes;
};
using ServerEvent = std::variant<ServerConnected, ServerDisconnected, ServerPacket>;

struct ClientConnected {};
struct ClientDisconnected {
    Disconnect why;
};
struct ClientPacket {
    Channel channel = Channel::Unreliable;
    std::vector<std::uint8_t> bytes;
};
using ClientEvent = std::variant<ClientConnected, ClientDisconnected, ClientPacket>;

enum class SendOutcome : std::uint8_t {
    Sent,          // handed to the network (which may still lose an unreliable message)
    NotConnected,  // dropped: no such connection, or not open yet
    TooLarge,      // dropped: over max_message_bytes. An encoder bug; counted in TransportStats::oversized
};

struct TransportStats {
    std::uint64_t bytes_sent = 0;
    std::uint64_t bytes_received = 0;
    std::uint64_t oversized = 0;        // refused sends and dropped receives over the size limit
    std::uint64_t receive_dropped = 0;  // unreliable messages dropped because nobody polled in time
};

// The server side of a transport. Events of one connection are ordered: ServerConnected, then its packets, then
// ServerDisconnected once. After `disconnect(id)` nothing more is reported for that id.
class ServerTransport {
public:
    ServerTransport() = default;
    ServerTransport(const ServerTransport&) = delete;
    ServerTransport& operator=(const ServerTransport&) = delete;
    ServerTransport(ServerTransport&&) = delete;
    ServerTransport& operator=(ServerTransport&&) = delete;
    virtual ~ServerTransport() = default;

    [[nodiscard]] virtual std::vector<ServerEvent> poll() = 0;
    virtual SendOutcome send(ConnectionId to, Channel channel, std::span<const std::uint8_t> bytes) = 0;
    // True while unreliable messages sent to `to` are still waiting to leave: the server then skips the whole next
    // broadcast (never half of one). The transport decides what "waiting" means.
    [[nodiscard]] virtual bool unreliable_backlogged(ConnectionId to) const = 0;
    virtual void disconnect(ConnectionId id) = 0;
    [[nodiscard]] virtual TransportStats stats() const = 0;
};

// The client side of a transport. A connection that cannot be made is one ClientDisconnected.
class ClientTransport {
public:
    ClientTransport() = default;
    ClientTransport(const ClientTransport&) = delete;
    ClientTransport& operator=(const ClientTransport&) = delete;
    ClientTransport(ClientTransport&&) = delete;
    ClientTransport& operator=(ClientTransport&&) = delete;
    virtual ~ClientTransport() = default;

    [[nodiscard]] virtual std::vector<ClientEvent> poll() = 0;
    virtual SendOutcome send(Channel channel, std::span<const std::uint8_t> bytes) = 0;
    [[nodiscard]] virtual bool unreliable_backlogged() const = 0;
    [[nodiscard]] virtual TransportStats stats() const = 0;
    // Starts connecting, for a transport made not to connect at once (DeferredClientTransport). Called every tick
    // once the client may say hello; does nothing after the first call and on transports that connect when made.
    virtual void start() {}
    // Closes the connection so the server hears the leave at once (`quit`). May wait up to a second for the close
    // to be sent.
    virtual void close() {}
};

// Makes the real transport. A std::function because it captures the address it connects to; it is not simulation
// state.
using ConnectClientTransport = std::function<std::unique_ptr<ClientTransport>()>;

// A client transport that connects only on `start` (a client waiting for a login token does not run into the
// server's join timeout). Failures of the made transport arrive as its own ClientDisconnected.
class DeferredClientTransport final : public ClientTransport {
public:
    explicit DeferredClientTransport(ConnectClientTransport connect);

    [[nodiscard]] std::vector<ClientEvent> poll() override;
    SendOutcome send(Channel channel, std::span<const std::uint8_t> bytes) override;
    [[nodiscard]] bool unreliable_backlogged() const override;
    [[nodiscard]] TransportStats stats() const override;
    void start() override;
    void close() override;
    [[nodiscard]] bool started() const {
        return inner_ != nullptr;
    }

private:
    ConnectClientTransport connect_;
    std::unique_ptr<ClientTransport> inner_;
};

}  // namespace retreat::engine_net
