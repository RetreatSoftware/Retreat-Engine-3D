// The native server (WebRTC on one UDP port, signaling and the optional web build over plain HTTP) and client.
#include <cstdint>
#include <cstdio>
#include <memory>
#include <print>
#include <span>
#include <utility>
#include <vector>

#include "client_network.hpp"
#include "network.hpp"
#include "retreat_engine_net/signaling_http.hpp"
#include "retreat_engine_net/webrtc_server.hpp"
#include "retreat_engine_netcore/server.hpp"

namespace retreat::engine_platform {
namespace {

// The WebRTC server with its signaling endpoint. Members are destroyed in reverse order: the endpoint, which calls
// into the server, goes first.
class SignaledServer final : public engine_net::ServerTransport {
public:
    SignaledServer(std::unique_ptr<engine_net::WebRtcServer> server,
                   std::unique_ptr<engine_net::SignalingHttpServer> signaling)
        : server_(std::move(server)), signaling_(std::move(signaling)) {}

    [[nodiscard]] std::vector<engine_net::ServerEvent> poll() override {
        return server_->poll();
    }
    engine_net::SendOutcome send(engine_net::ConnectionId to, engine_net::Channel channel,
                                 std::span<const std::uint8_t> bytes) override {
        return server_->send(to, channel, bytes);
    }
    [[nodiscard]] bool unreliable_backlogged(engine_net::ConnectionId to) const override {
        return server_->unreliable_backlogged(to);
    }
    void disconnect(engine_net::ConnectionId id) override {
        server_->disconnect(id);
    }
    [[nodiscard]] engine_net::TransportStats stats() const override {
        return server_->stats();
    }

private:
    std::unique_ptr<engine_net::WebRtcServer> server_;
    std::unique_ptr<engine_net::SignalingHttpServer> signaling_;
};

// `--server <port>`: that UDP port, and signaling on the same TCP port (`--serve-web`: page and signaling on the web
// port). Port 0 picks free ones.
std::expected<void, std::string> install_webrtc_server(engine_api::App& app,
                                                       const engine_core::LaunchOptions& options) {
    const engine_netcore::ServerConfig server_config;
    engine_net::WebRtcServerConfig transport;
    transport.udp_port = options.net.port;
    transport.max_connections = server_config.limits.max_connections;
    std::unique_ptr<engine_net::WebRtcServer> server;
    std::unique_ptr<engine_net::SignalingHttpServer> signaling;
    // With both ports free to choose, the UDP port's number may be taken on TCP: try another pair.
    const int attempts = options.net.port == 0 && !options.web ? 8 : 1;
    for (int attempt = 1; signaling == nullptr; ++attempt) {
        auto started = engine_net::WebRtcServer::start(transport);
        if (!started) {
            return std::unexpected("--server: " + started.error().message);
        }
        engine_net::SignalingHttpConfig http;
        http.port = options.web ? options.web->port : (*started)->udp_port();
        http.web_root = options.web ? options.web->directory : std::string();
        auto endpoint = engine_net::SignalingHttpServer::start(http, **started);
        if (endpoint) {
            server = std::move(*started);
            signaling = std::move(*endpoint);
        } else if (attempt == attempts) {
            return std::unexpected("--server: " + endpoint.error().message);
        }
    }
    std::println("retreat-net: listening on UDP port {}, signaling http://127.0.0.1:{}", server->udp_port(),
                 signaling->port());
    if (options.web) {
        const std::string host = options.web->lan_address.value_or("<this computer's address>");
        std::println(
            "retreat-web: players open http://{}:{}/?connect= (on this computer: http://127.0.0.1:{}/?connect=)", host,
            signaling->port(), signaling->port());
        std::println(
            "retreat-web: if Windows asks about the firewall, allow this app on Private networks (TCP port {} "
            "and UDP port {})",
            signaling->port(), server->udp_port());
    }
    std::fflush(stdout);
    engine_netcore::install_server(app, server_config,
                                   std::make_unique<SignaledServer>(std::move(server), std::move(signaling)));
    return {};
}

}  // namespace

std::expected<void, std::string> install_network(engine_api::App& app, const engine_core::LaunchOptions& options) {
    if (options.net.cert_hash) {
        return std::unexpected(
            std::string("--cert-hash belongs to the Rust build's WebTransport; the C++ server is "
                        "plain http (leave it out)"));
    }
    if (options.net.mode == engine_core::NetLaunch::Mode::Server) {
        return install_webrtc_server(app, options);
    }
    if (options.net.mode == engine_core::NetLaunch::Mode::Client) {
        install_webrtc_client(app, options);
    }
    return {};
}

}  // namespace retreat::engine_platform
