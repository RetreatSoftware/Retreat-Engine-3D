// One libdatachannel connection with its two channels (native only), shared by the server and the client.
//
// Threading: libdatachannel calls back on its own threads. Callbacks only write into PeerInbox (under its mutex)
// and hold it weakly; everything else happens on the owner's thread in Peer::poll. A PeerConnection or channel is
// never destroyed inside one of its callbacks: only ~Peer destroys, after resetting them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <rtc/rtc.hpp>
#include <span>
#include <string>
#include <vector>

#include "retreat_engine_net/liveness.hpp"
#include "retreat_engine_net/transport.hpp"

namespace retreat::engine_net {

// What a connection may hold until the owner polls. A stalled loop loses the oldest unreliable messages; reliable
// ones past the byte limit end the connection. A peer whose two channels are not both open yet (nothing is taken
// from it) gets a small budget, so a hostile one cannot fill the memory of a server during a handshake.
inline constexpr std::size_t max_queued_unreliable = 1024;
inline constexpr std::size_t max_queued_reliable_bytes = std::size_t{4} * 1024 * 1024;
inline constexpr std::size_t max_early_messages = 16;
inline constexpr std::size_t max_early_bytes = max_reliable_message_bytes;

[[nodiscard]] std::int64_t steady_now_ms();

// libdatachannel's process-wide settings and shutdown: hold one as long as any connection lives.
[[nodiscard]] std::shared_ptr<void> acquire_runtime();
// How many times a runtime started while another was still cleaning up (must stay 0; the test hammers it).
[[nodiscard]] std::uint64_t runtime_overlaps();

// The received side of a connection.
class MessageQueue {
public:
    struct Message {
        Channel channel = Channel::Unreliable;
        std::vector<std::uint8_t> bytes;
    };

    // False when a limit is exceeded or a reliable message is oversized: close the connection. `open`: both
    // channels are open, so the owner takes what is queued.
    [[nodiscard]] bool push(Channel channel, std::span<const std::uint8_t> bytes, bool open, TransportStats& stats);
    [[nodiscard]] std::vector<Message> take_all();

private:
    std::deque<Message> messages_;
    std::size_t unreliable_ = 0;
    std::size_t bytes_ = 0;
    std::size_t reliable_bytes_ = 0;
};

struct PeerInbox {
    std::mutex mutex;
    MessageQueue queue;
    std::array<std::shared_ptr<rtc::DataChannel>, 2> channels;
    std::array<bool, 2> open{};
    std::optional<Disconnect> closed;
    std::int64_t heard_ms = 0;
    TransportStats stats;  // the receive side

    // Keeps the first reason.
    void fail(CloseReason reason, std::string text);
};

struct PeerPoll {
    bool connected_now = false;
    std::vector<MessageQueue::Message> messages;
    std::optional<Disconnect> disconnected;
};

class Peer {
public:
    Peer(const rtc::Configuration& config, std::int64_t handshake_timeout_ms, std::int64_t idle_timeout_ms);
    Peer(const Peer&) = delete;
    Peer& operator=(const Peer&) = delete;
    Peer(Peer&&) = delete;
    Peer& operator=(Peer&&) = delete;
    ~Peer();

    [[nodiscard]] rtc::PeerConnection& connection() {
        return *connection_;
    }
    [[nodiscard]] const std::shared_ptr<PeerInbox>& inbox() const {
        return inbox_;
    }
    // Watches a channel this side created or was offered. False: not one of the two channels.
    bool attach(const std::shared_ptr<rtc::DataChannel>& channel);
    // Creates both channels (the client's side).
    void create_channels();

    [[nodiscard]] PeerPoll poll(std::int64_t now_ms);
    SendOutcome send(Channel channel, std::span<const std::uint8_t> bytes, TransportStats& stats);
    [[nodiscard]] bool unreliable_backlogged() const;
    [[nodiscard]] bool connected() const {
        return connected_;
    }
    // Adds what this peer received to `stats`.
    void add_receive_stats(TransportStats& stats) const;
    // Closes and waits up to `wait_ms` for the close to be sent.
    void close(std::int64_t wait_ms);

private:
    [[nodiscard]] std::shared_ptr<rtc::DataChannel> channel(Channel which) const;

    std::shared_ptr<void> runtime_;
    std::shared_ptr<PeerInbox> inbox_;
    std::shared_ptr<rtc::PeerConnection> connection_;
    std::int64_t created_ms_;
    std::int64_t handshake_timeout_ms_;
    LivenessTracker liveness_;
    bool connected_ = false;
    bool ended_ = false;
};

}  // namespace retreat::engine_net
