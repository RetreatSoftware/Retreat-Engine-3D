#include "peer.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>
#include <variant>

namespace retreat::engine_net {

namespace {

constexpr std::size_t index_of(Channel channel) {
    return static_cast<std::size_t>(channel);
}

// The process-wide libdatachannel state. Every change of the user count, the start (settings) and the end
// (`rtc::Cleanup`) happen under one mutex, so a connection made while the last one is still being cleaned up waits
// for the cleanup and then starts a fresh runtime (decided N7, 2026-12-16: with a `weak_ptr` and a destructor that ran
// `Cleanup` outside the mutex, a new runtime could start, with peers, while the old one was cleaning up).
struct RuntimeState {
    std::mutex mutex;
    int users = 0;
    bool cleaning = false;  // set and cleared under `mutex`; read by the overlap counter only
    std::atomic<std::uint64_t> overlaps = 0;
};

RuntimeState& runtime_state() {
    static RuntimeState state;
    return state;
}

// One per connection or server; its life is one use of the runtime.
struct RuntimeUse {
    RuntimeUse() {
        RuntimeState& state = runtime_state();
        const std::scoped_lock lock(state.mutex);
        if (state.users == 0) {
            if (state.cleaning) {
                ++state.overlaps;
            }
            // Survives an outage of 20 s (spike N); the defaults give up after about 8 s.
            rtc::SctpSettings settings;
            settings.maxRetransmitAttempts = 30;
            settings.maxRetransmitTimeout = std::chrono::milliseconds(2000);
            rtc::SetSctpSettings(settings);
        }
        ++state.users;
    }
    RuntimeUse(const RuntimeUse&) = delete;
    RuntimeUse& operator=(const RuntimeUse&) = delete;
    RuntimeUse(RuntimeUse&&) = delete;
    RuntimeUse& operator=(RuntimeUse&&) = delete;
    ~RuntimeUse() {
        RuntimeState& state = runtime_state();
        const std::scoped_lock lock(state.mutex);
        if (--state.users == 0) {
            state.cleaning = true;
            try {
                rtc::Cleanup().wait();
            } catch (const std::exception& error) {
                std::fputs(error.what(), stderr);
            }
            state.cleaning = false;
        }
    }
};

}  // namespace

std::int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::shared_ptr<void> acquire_runtime() {
    return std::make_shared<RuntimeUse>();
}

std::uint64_t runtime_overlaps() {
    return runtime_state().overlaps.load();
}

bool MessageQueue::push(Channel channel, std::span<const std::uint8_t> bytes, bool open, TransportStats& stats) {
    if (bytes.size() > max_message_bytes(channel)) {
        ++stats.oversized;
        // A dropped reliable message would break the channel's promise.
        return channel == Channel::Unreliable;
    }
    stats.bytes_received += bytes.size();
    if (is_heartbeat(bytes) && channel == Channel::Unreliable) {
        return true;
    }
    if (!open && (messages_.size() >= max_early_messages || bytes_ + bytes.size() > max_early_bytes)) {
        return false;
    }
    if (channel == Channel::Unreliable) {
        if (unreliable_ >= max_queued_unreliable) {
            for (auto message = messages_.begin(); message != messages_.end(); ++message) {
                if (message->channel == Channel::Unreliable) {
                    bytes_ -= message->bytes.size();
                    messages_.erase(message);
                    --unreliable_;
                    ++stats.receive_dropped;
                    break;
                }
            }
        }
        ++unreliable_;
    } else {
        if (reliable_bytes_ + bytes.size() > max_queued_reliable_bytes) {
            return false;
        }
        reliable_bytes_ += bytes.size();
    }
    bytes_ += bytes.size();
    messages_.push_back(Message{.channel = channel, .bytes = {bytes.begin(), bytes.end()}});
    return true;
}

std::vector<MessageQueue::Message> MessageQueue::take_all() {
    std::vector<Message> out(std::make_move_iterator(messages_.begin()), std::make_move_iterator(messages_.end()));
    messages_.clear();
    unreliable_ = 0;
    bytes_ = 0;
    reliable_bytes_ = 0;
    return out;
}

void PeerInbox::fail(CloseReason reason, std::string text) {
    const std::scoped_lock lock(mutex);
    if (!closed) {
        closed = Disconnect{.reason = reason, .text = std::move(text)};
    }
}

Peer::Peer(const rtc::Configuration& config, std::int64_t handshake_timeout_ms, std::int64_t idle_timeout_ms)
    : runtime_(acquire_runtime()),
      inbox_(std::make_shared<PeerInbox>()),
      connection_(std::make_shared<rtc::PeerConnection>(config)),
      created_ms_(steady_now_ms()),
      handshake_timeout_ms_(handshake_timeout_ms),
      liveness_(created_ms_, idle_timeout_ms) {
    const std::weak_ptr<PeerInbox> weak = inbox_;
    connection_->onStateChange([weak](rtc::PeerConnection::State state) {
        const auto inbox = weak.lock();
        if (!inbox) {
            return;
        }
        // `Disconnected` may recover; only these two are final.
        if (state == rtc::PeerConnection::State::Failed) {
            inbox->fail(CloseReason::Failed, "the connection failed");
        } else if (state == rtc::PeerConnection::State::Closed) {
            inbox->fail(CloseReason::Closed, "the connection was closed");
        }
    });
}

Peer::~Peer() {
    connection_->resetCallbacks();
    std::array<std::shared_ptr<rtc::DataChannel>, 2> channels;
    {
        const std::scoped_lock lock(inbox_->mutex);
        channels.swap(inbox_->channels);
    }
    for (const auto& data_channel : channels) {
        if (data_channel) {
            data_channel->resetCallbacks();
        }
    }
    connection_->close();
}

bool Peer::attach(const std::shared_ptr<rtc::DataChannel>& data_channel) {
    const std::string label = data_channel->label();
    Channel which = Channel::Unreliable;
    if (label == channel_label(Channel::Reliable)) {
        which = Channel::Reliable;
    } else if (label != channel_label(Channel::Unreliable)) {
        return false;
    }
    const std::weak_ptr<PeerInbox> weak = inbox_;
    {
        const std::scoped_lock lock(inbox_->mutex);
        inbox_->channels[index_of(which)] = data_channel;
    }
    data_channel->onOpen([weak, which]() {
        if (const auto inbox = weak.lock()) {
            const std::scoped_lock lock(inbox->mutex);
            inbox->open[index_of(which)] = true;
            inbox->heard_ms = steady_now_ms();
        }
    });
    data_channel->onClosed([weak]() {
        if (const auto inbox = weak.lock()) {
            inbox->fail(CloseReason::Closed, "the other side closed the connection");
        }
    });
    data_channel->onMessage([weak, which](rtc::message_variant message) {
        const auto inbox = weak.lock();
        const auto* bytes = std::get_if<rtc::binary>(&message);
        if (!inbox || bytes == nullptr) {
            return;
        }
        const std::span<const std::uint8_t> view(reinterpret_cast<const std::uint8_t*>(bytes->data()), bytes->size());
        bool keep = true;
        {
            const std::scoped_lock lock(inbox->mutex);
            inbox->heard_ms = steady_now_ms();
            keep = inbox->queue.push(which, view, inbox->open[0] && inbox->open[1], inbox->stats);
        }
        if (!keep) {
            inbox->fail(CloseReason::Protocol, "the connection was flooded or sent an oversized message");
        }
    });
    // A channel offered by the other side is already open.
    if (data_channel->isOpen()) {
        const std::scoped_lock lock(inbox_->mutex);
        inbox_->open[index_of(which)] = true;
        inbox_->heard_ms = steady_now_ms();
    }
    return true;
}

void Peer::create_channels() {
    rtc::DataChannelInit unreliable;
    unreliable.reliability.unordered = true;
    unreliable.reliability.maxPacketLifeTime = std::chrono::milliseconds(100);
    attach(connection_->createDataChannel(channel_label(Channel::Unreliable), unreliable));
    attach(connection_->createDataChannel(channel_label(Channel::Reliable)));
}

PeerPoll Peer::poll(std::int64_t now_ms) {
    PeerPoll result;
    if (ended_) {
        return result;
    }
    std::optional<Disconnect> closed;
    {
        const std::scoped_lock lock(inbox_->mutex);
        if (!connected_ && inbox_->open[0] && inbox_->open[1]) {
            connected_ = true;
            result.connected_now = true;
        }
        // Messages wait until both channels are open, so none precedes the connected event.
        if (connected_) {
            result.messages = inbox_->queue.take_all();
            liveness_.heard(inbox_->heard_ms);
        }
        closed = inbox_->closed;
    }
    const bool timed_out = liveness_.poll_timed_out(now_ms);
    if (!closed && connected_ && timed_out) {
        closed = Disconnect{.reason = CloseReason::TimedOut, .text = "nothing was heard for the idle timeout"};
    }
    if (!closed && !connected_ && now_ms - created_ms_ > handshake_timeout_ms_) {
        closed = Disconnect{.reason = CloseReason::Failed, .text = "the channels did not open in time"};
    }
    if (closed) {
        ended_ = true;
        result.disconnected = std::move(closed);
    } else if (connected_ && liveness_.heartbeat_due(now_ms)) {
        TransportStats ignored;
        send(Channel::Unreliable, heartbeat_message, ignored);
    }
    return result;
}

std::shared_ptr<rtc::DataChannel> Peer::channel(Channel which) const {
    const std::scoped_lock lock(inbox_->mutex);
    return inbox_->channels[index_of(which)];
}

SendOutcome Peer::send(Channel which, std::span<const std::uint8_t> bytes, TransportStats& stats) {
    if (bytes.size() > max_message_bytes(which)) {
        ++stats.oversized;
        return SendOutcome::TooLarge;
    }
    const auto data_channel = channel(which);
    if (!connected_ || ended_ || !data_channel || !data_channel->isOpen()) {
        return SendOutcome::NotConnected;
    }
    try {
        data_channel->send(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    } catch (const std::exception&) {
        // Closed between the check and the send; `poll` reports it.
        return SendOutcome::NotConnected;
    }
    stats.bytes_sent += bytes.size();
    liveness_.sent(steady_now_ms());
    return SendOutcome::Sent;
}

bool Peer::unreliable_backlogged() const {
    const auto data_channel = channel(Channel::Unreliable);
    return data_channel && data_channel->bufferedAmount() > 0;
}

void Peer::add_receive_stats(TransportStats& stats) const {
    const std::scoped_lock lock(inbox_->mutex);
    stats.bytes_received += inbox_->stats.bytes_received;
    stats.oversized += inbox_->stats.oversized;
    stats.receive_dropped += inbox_->stats.receive_dropped;
}

void Peer::close(std::int64_t wait_ms) {
    ended_ = true;
    connection_->close();
    const std::int64_t deadline = steady_now_ms() + wait_ms;
    while (connection_->state() != rtc::PeerConnection::State::Closed && steady_now_ms() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

}  // namespace retreat::engine_net
