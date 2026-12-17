#include "retreat_engine_net/webrtc_client.hpp"

#include <httplib.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "peer.hpp"

namespace retreat::engine_net {

namespace {

// How long the signaling request may take to reach the server. `close` cannot interrupt a pending connect, so this
// is also how long quitting can take while the server is unreachable.
constexpr int connect_timeout_seconds = 2;
// How long `close` waits for the close to reach the network (the Rust CLIENT_CLOSE_WAIT).
constexpr std::int64_t close_wait_ms = 1'000;

rtc::Configuration client_configuration() {
    rtc::Configuration config;
    config.disableAutoNegotiation = true;
    config.maxMessageSize = max_reliable_message_bytes;
    return config;
}

class Client final : public ClientTransport {
public:
    explicit Client(const WebRtcClientConfig& config)
        : peer_(client_configuration(), config.handshake_timeout_ms, config.idle_timeout_ms) {
        // The library is built without TLS: another scheme would make it throw.
        if (!config.signaling_url.starts_with("http://")) {
            peer_.inbox()->fail(CloseReason::Failed,
                                "the native client signals over http:// only, got `" + config.signaling_url + "`");
            return;
        }
        deadline_ms_ = steady_now_ms() + config.handshake_timeout_ms;
        retry_wait_ = std::chrono::milliseconds(config.retry_wait_ms);
        try {
            http_ = std::make_shared<httplib::Client>(config.signaling_url);
            http_->set_connection_timeout(connect_timeout_seconds);
            http_->set_read_timeout(static_cast<int>(config.handshake_timeout_ms / 1000));
            http_->set_write_timeout(static_cast<int>(config.handshake_timeout_ms / 1000));
            peer_.create_channels();
            peer_.connection().setLocalDescription(rtc::Description::Type::Offer);
            const auto offer = peer_.connection().localDescription();
            if (!offer) {
                peer_.inbox()->fail(CloseReason::Failed, "no SDP offer could be made");
                return;
            }
            // The request blocks, so it runs on its own thread; ~Client stops and joins it.
            signaling_ = std::thread(&Client::signal, this, std::string(*offer), config.signaling_url);
        } catch (const std::exception& error) {
            peer_.inbox()->fail(CloseReason::Failed, std::string("cannot connect: ") + error.what());
        }
    }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    Client(Client&&) = delete;
    Client& operator=(Client&&) = delete;
    ~Client() override {
        join_signaling();
    }

    std::vector<ClientEvent> poll() override {
        std::vector<ClientEvent> events;
        PeerPoll polled = peer_.poll(steady_now_ms());
        if (polled.connected_now) {
            events.emplace_back(ClientConnected{});
        }
        for (auto& message : polled.messages) {
            events.emplace_back(ClientPacket{.channel = message.channel, .bytes = std::move(message.bytes)});
        }
        if (polled.disconnected) {
            events.emplace_back(ClientDisconnected{.why = std::move(*polled.disconnected)});
        }
        return events;
    }

    SendOutcome send(Channel channel, std::span<const std::uint8_t> bytes) override {
        return peer_.send(channel, bytes, stats_);
    }

    [[nodiscard]] bool unreliable_backlogged() const override {
        return peer_.unreliable_backlogged();
    }

    [[nodiscard]] TransportStats stats() const override {
        TransportStats total = stats_;
        peer_.add_receive_stats(total);
        return total;
    }

    void close() override {
        join_signaling();
        peer_.close(close_wait_ms);
    }

private:
    // Only answers that mean the server never took the offer: it must not be given one twice.
    [[nodiscard]] bool ask_again(const httplib::Result& response) const {
        const bool not_taken = response ? response->status == 503
                                        : response.error() == httplib::Error::Connection ||
                                              response.error() == httplib::Error::ConnectionTimeout;
        const auto next_attempt = retry_wait_ + std::chrono::seconds(connect_timeout_seconds);
        return not_taken && !stopping_ &&
               steady_now_ms() + std::chrono::milliseconds(next_attempt).count() < deadline_ms_;
    }

    void signal(const std::string& offer, const std::string& url) {
        try {
            auto response = http_->Post("/rtc", offer, "application/sdp");
            while (ask_again(response)) {
                std::this_thread::sleep_for(retry_wait_);
                response = http_->Post("/rtc", offer, "application/sdp");
            }
            if (!response) {
                peer_.inbox()->fail(CloseReason::Failed, "cannot reach the signaling endpoint " + url +
                                                             "/rtc: " + httplib::to_string(response.error()));
            } else if (response->status != 200) {
                peer_.inbox()->fail(CloseReason::Failed, "the server refused the connection (" + url + "/rtc said " +
                                                             std::to_string(response->status) + "): " + response->body);
            } else {
                peer_.connection().setRemoteDescription(
                    rtc::Description(response->body, rtc::Description::Type::Answer));
            }
        } catch (const std::exception& error) {
            peer_.inbox()->fail(CloseReason::Failed, std::string("signaling failed: ") + error.what());
        }
    }

    void join_signaling() {
        if (signaling_.joinable()) {
            stopping_ = true;
            http_->stop();
            signaling_.join();
        }
    }

    Peer peer_;
    std::shared_ptr<httplib::Client> http_;
    std::thread signaling_;
    std::atomic<bool> stopping_ = false;
    std::int64_t deadline_ms_ = 0;
    // A server that is busy with other joins (503), or did not accept the connection in time (a loaded machine), is
    // asked again after this long, while another attempt still fits before the handshake times out.
    std::chrono::milliseconds retry_wait_{200};
    TransportStats stats_;
};

}  // namespace

std::unique_ptr<ClientTransport> connect_webrtc(const WebRtcClientConfig& config) {
    return std::make_unique<Client>(config);
}

}  // namespace retreat::engine_net
