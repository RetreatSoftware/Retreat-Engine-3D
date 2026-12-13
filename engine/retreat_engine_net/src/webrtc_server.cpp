#include "retreat_engine_net/webrtc_server.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <future>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "peer.hpp"

namespace retreat::engine_net {

namespace {

// How many free ports `start` tries before it gives up.
constexpr int port_attempts = 16;

// A free UDP port for `udp_port = 0`: libdatachannel's shared-port mode needs a number. Winsock only; a server on
// another system needs its own version here.
std::expected<std::uint16_t, NetError> free_udp_port() {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return std::unexpected(NetError{.code = NetErrorCode::Port, .message = "cannot start Winsock"});
    }
    const SOCKET socket_handle = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    int length = sizeof(address);
    std::uint16_t port = 0;
    const auto no_socket = INVALID_SOCKET;
    if (socket_handle != no_socket &&
        ::bind(socket_handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
        ::getsockname(socket_handle, reinterpret_cast<sockaddr*>(&address), &length) == 0) {
        port = ntohs(address.sin_port);
    }
    if (socket_handle != no_socket) {
        closesocket(socket_handle);
    }
    WSACleanup();
    if (port == 0) {
        return std::unexpected(
            NetError{.code = NetErrorCode::Port, .message = "cannot find a free UDP port; pass one explicitly"});
    }
    return port;
}

struct HeldPort {
    std::unique_ptr<rtc::IceUdpMuxListener> mux;
    std::uint16_t port = 0;
};

// Binds the shared UDP socket now and holds it for the server's life. Only picking a free number here, and letting
// the first connection bind it, left a gap in which another process could take it: that server then answered no one.
std::expected<HeldPort, NetError> hold_udp_port(const WebRtcServerConfig& config) {
    const auto bind_address =
        config.bind_address.empty() ? std::nullopt : std::optional<std::string>(config.bind_address);
    const int attempts = config.udp_port == 0 ? port_attempts : 1;
    std::string reason;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        std::uint16_t port = config.udp_port;
        if (port == 0) {
            const auto found = free_udp_port();
            if (!found) {
                return std::unexpected(found.error());
            }
            port = *found;
        }
        try {
            return HeldPort{.mux = std::make_unique<rtc::IceUdpMuxListener>(port, bind_address), .port = port};
        } catch (const std::exception& error) {
            // libdatachannel reports a port it cannot bind by throwing.
            reason = "cannot open UDP port " + std::to_string(port) + " (" + error.what() + "); is it in use?";
        }
    }
    return std::unexpected(NetError{.code = NetErrorCode::Port, .message = reason});
}

class Server final : public WebRtcServer {
public:
    Server(WebRtcServerConfig config, HeldPort held)
        : config_(std::move(config)), port_(held.port), mux_(std::move(held.mux)) {}

    std::expected<std::string, NetError> accept_offer(std::string_view offer_sdp) override;

    std::uint16_t udp_port() const override {
        return port_;
    }

    std::vector<ServerEvent> poll() override {
        std::vector<ServerEvent> events;
        std::vector<std::unique_ptr<Peer>> dead;
        const std::scoped_lock lock(mutex_);
        const std::int64_t now = steady_now_ms();
        for (auto entry = peers_.begin(); entry != peers_.end();) {
            const ConnectionId id = entry->first;
            const bool was_connected = entry->second->connected();
            PeerPoll polled = entry->second->poll(now);
            if (polled.connected_now) {
                events.emplace_back(ServerConnected{.connection = id});
            }
            for (auto& message : polled.messages) {
                events.emplace_back(
                    ServerPacket{.from = id, .channel = message.channel, .bytes = std::move(message.bytes)});
            }
            if (!polled.disconnected) {
                ++entry;
                continue;
            }
            // A handshake that never finished was never reported, so its end is not either.
            if (was_connected || polled.connected_now) {
                events.emplace_back(ServerDisconnected{.connection = id, .why = std::move(*polled.disconnected)});
            }
            entry->second->add_receive_stats(stats_);
            dead.push_back(std::move(entry->second));
            entry = peers_.erase(entry);
        }
        return events;
    }

    SendOutcome send(ConnectionId to, Channel channel, std::span<const std::uint8_t> bytes) override {
        const std::scoped_lock lock(mutex_);
        const auto found = peers_.find(to);
        return found == peers_.end() ? SendOutcome::NotConnected : found->second->send(channel, bytes, stats_);
    }

    bool unreliable_backlogged(ConnectionId to) const override {
        const std::scoped_lock lock(mutex_);
        const auto found = peers_.find(to);
        return found != peers_.end() && found->second->unreliable_backlogged();
    }

    void disconnect(ConnectionId id) override {
        std::unique_ptr<Peer> gone;
        {
            const std::scoped_lock lock(mutex_);
            if (const auto found = peers_.find(id); found != peers_.end()) {
                found->second->add_receive_stats(stats_);
                gone = std::move(found->second);
                peers_.erase(found);
            }
        }
    }

    TransportStats stats() const override {
        const std::scoped_lock lock(mutex_);
        TransportStats total = stats_;
        for (const auto& [id, peer] : peers_) {
            peer->add_receive_stats(total);
        }
        return total;
    }

private:
    // Takes a join slot before any work is done for an offer; false when the server is full or busy.
    bool reserve_join() {
        const std::scoped_lock lock(mutex_);
        std::size_t pending = joining_;
        for (const auto& [id, existing] : peers_) {
            pending += existing->connected() ? 0 : 1;
        }
        if (peers_.size() + joining_ >= config_.max_connections || pending >= config_.max_pending) {
            return false;
        }
        ++joining_;
        return true;
    }
    void release_join() {
        const std::scoped_lock lock(mutex_);
        --joining_;
    }
    std::expected<std::string, NetError> answer_offer(std::string_view offer_sdp);

    // Declared first so the library outlives every peer: peers come and go on two threads, and its shutdown must
    // never run while one is being made.
    std::shared_ptr<void> runtime_ = acquire_runtime();
    std::size_t joining_ = 0;
    WebRtcServerConfig config_;
    std::uint16_t port_;
    // Declared before the peers, which use its socket, so it closes after them.
    std::unique_ptr<rtc::IceUdpMuxListener> mux_;
    mutable std::mutex mutex_;
    // Ordered by id so events come out in a fixed order.
    std::map<ConnectionId, std::unique_ptr<Peer>> peers_;
    ConnectionId next_id_ = 0;
    TransportStats stats_;
};

std::expected<std::string, NetError> Server::accept_offer(std::string_view offer_sdp) {
    if (!reserve_join()) {
        return std::unexpected(
            NetError{.code = NetErrorCode::Busy, .message = "the server is full or busy with other joins; try again"});
    }
    auto answer = answer_offer(offer_sdp);
    release_join();
    return answer;
}

std::expected<std::string, NetError> Server::answer_offer(std::string_view offer_sdp) {
    rtc::Configuration config;
    config.enableIceUdpMux = true;
    config.portRangeBegin = port_;
    config.portRangeEnd = port_;
    config.maxMessageSize = max_reliable_message_bytes;
    if (!config_.bind_address.empty()) {
        config.bindAddress = config_.bind_address;
    }
    try {
        auto peer = std::make_unique<Peer>(config, config_.handshake_timeout_ms, config_.idle_timeout_ms);
        const std::weak_ptr<PeerInbox> inbox = peer->inbox();
        auto gathered = std::make_shared<std::promise<void>>();
        auto ready = gathered->get_future();
        peer->connection().onGatheringStateChange([gathered](rtc::PeerConnection::GatheringState state) {
            if (state == rtc::PeerConnection::GatheringState::Complete) {
                gathered->set_value();
            }
        });
        // `peer` outlives its callbacks: ~Peer resets them before it goes.
        peer->connection().onDataChannel([raw = peer.get(), inbox](const std::shared_ptr<rtc::DataChannel>& channel) {
            const auto alive = inbox.lock();
            if (alive && !raw->attach(channel)) {
                alive->fail(CloseReason::Protocol, "the client opened an unknown channel");
            }
        });
        peer->connection().setRemoteDescription(
            rtc::Description(std::string(offer_sdp), rtc::Description::Type::Offer));
        if (ready.wait_for(std::chrono::milliseconds(config_.handshake_timeout_ms)) != std::future_status::ready) {
            return std::unexpected(
                NetError{.code = NetErrorCode::Timeout, .message = "gathering the server's addresses took too long"});
        }
        const auto answer = peer->connection().localDescription();
        if (!answer) {
            return std::unexpected(NetError{.code = NetErrorCode::BadOffer, .message = "the offer produced no answer"});
        }
        std::string sdp(*answer);

        const std::scoped_lock lock(mutex_);
        peers_.emplace(next_id_++, std::move(peer));
        return sdp;
    } catch (const std::exception& error) {
        // libdatachannel reports bad input by throwing.
        return std::unexpected(
            NetError{.code = NetErrorCode::BadOffer, .message = std::string("the offer was refused: ") + error.what()});
    }
}

}  // namespace

std::expected<std::unique_ptr<WebRtcServer>, NetError> WebRtcServer::start(const WebRtcServerConfig& config) {
    const auto runtime = acquire_runtime();
    auto held = hold_udp_port(config);
    if (!held) {
        return std::unexpected(held.error());
    }
    return std::make_unique<Server>(config, std::move(*held));
}

}  // namespace retreat::engine_net
