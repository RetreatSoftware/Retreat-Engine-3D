// The native server (WebRTC on one UDP port, signaling and the optional web build over plain HTTP) and client.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "client_network.hpp"
#include "network.hpp"
#include "retreat_engine_net/signaling_http.hpp"
#include "retreat_engine_net/webrtc_server.hpp"
#include "retreat_engine_netcore/server.hpp"
#include "retreat_engine_site/http_platform.hpp"
#include "retreat_engine_site/relay.hpp"

namespace retreat::engine_platform {
namespace {

// The WebRTC server with its signaling endpoint. Members are destroyed in reverse order: the endpoint, which calls
// into the server, goes first.
class SignaledServer final : public engine_net::ServerTransport {
public:
    SignaledServer(std::unique_ptr<engine_net::WebRtcServer> server,
                   std::unique_ptr<engine_net::SignalingHttpServer> signaling,
                   std::unique_ptr<engine_site::RelayClient> relay, std::optional<std::string> offer_file)
        : server_(std::move(server)),
          signaling_(std::move(signaling)),
          offer_file_(std::move(offer_file)),
          relay_(std::move(relay)) {}
    SignaledServer(const SignaledServer&) = delete;
    SignaledServer& operator=(const SignaledServer&) = delete;
    SignaledServer(SignaledServer&&) = delete;
    SignaledServer& operator=(SignaledServer&&) = delete;
    // The offer file would otherwise keep naming a server that is gone.
    // NOLINTNEXTLINE(bugprone-exception-escape): only out of memory or a failed join could throw, both fatal.
    ~SignaledServer() override {
        relay_.reset();  // nothing writes the file after this
        if (offer_file_) {
            std::error_code ignored;
            std::filesystem::remove(*offer_file_, ignored);
        }
    }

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
    std::optional<std::string> offer_file_;
    std::unique_ptr<engine_site::RelayClient> relay_;  // only on a server linked to a website
};

// `--server-offer-file`: the offer the website serves beside the build. Written whole, then renamed into place.
void write_offer_file(const std::string& path, const std::string& server_id) {
    const std::string temporary = path + ".tmp";
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out << R"({"server_id":")" << server_id << R"("})";
    out.close();
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (!out || error) {
        std::println(stderr, "retreat-relay: cannot write the server offer file {}", path);
    }
}

// The outbound connection to the website: browsers' offers come in through it and the server answers them.
std::unique_ptr<engine_site::RelayClient> start_relay(const engine_site::PlatformConfig& platform,
                                                      engine_net::WebRtcServer& server,
                                                      const std::optional<std::string>& offer_file) {
    engine_site::RelayConfig relay;
    relay.platform = platform;
    relay.nonce = engine_site::new_relay_nonce();
    relay.answer = [&server](std::string_view offer) -> std::expected<std::string, std::string> {
        auto answer = server.accept_offer(offer);
        if (!answer) {
            return std::unexpected(answer.error().message);
        }
        return std::move(*answer);
    };
    if (offer_file) {
        relay.registered = [path = *offer_file](const std::string& server_id) { write_offer_file(path, server_id); };
    }
    return std::make_unique<engine_site::RelayClient>(std::move(relay));
}

// `--server <port>`: that UDP port, and signaling on the same TCP port (`--serve-web`: page and signaling on the web
// port). Port 0 picks free ones.
std::expected<void, std::string> install_webrtc_server(engine_api::App& app,
                                                       const engine_core::LaunchOptions& options) {
    const auto platform = engine_site::platform_config_from_env();
    if (!platform) {
        return std::unexpected(platform.error());
    }
    if (options.server_offer_file && !*platform) {
        return std::unexpected(std::format("--server-offer-file needs a website: set {} and {}",
                                           engine_site::platform_url_variable, engine_site::platform_key_variable));
    }
    if (options.web && *platform) {
        // LAN pages carry no play token, so a website-linked server would refuse every one of them.
        return std::unexpected(std::format("--serve-web is LAN play without a website: unset {} to use it",
                                           engine_site::platform_url_variable));
    }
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
        if (*platform) {
            // Website players come through the relay: nothing else needs to reach this computer over TCP.
            http.bind_address = "127.0.0.1";
        }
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
        std::optional<std::string> lan = options.web->lan_address;
        if (!lan) {
            lan = engine_net::detect_lan_address();
        }
        const std::string host = lan.value_or("<this computer's address>");
        std::println(
            "retreat-web: players open http://{}:{}/?connect= (on this computer: http://127.0.0.1:{}/?connect=)", host,
            signaling->port(), signaling->port());
        std::println(
            "retreat-web: if Windows asks about the firewall, allow this app on Private networks (TCP port {} "
            "and UDP port {})",
            signaling->port(), server->udp_port());
    }
    std::fflush(stdout);
    std::unique_ptr<engine_site::RelayClient> relay;
    if (*platform) {
        relay = start_relay(**platform, *server, options.server_offer_file);
    }
    engine_netcore::install_server(app, server_config,
                                   std::make_unique<SignaledServer>(std::move(server), std::move(signaling),
                                                                    std::move(relay), options.server_offer_file));
    if (*platform) {
        // After the server and the game's plugins: the website decides who a player is.
        engine_site::install_platform(app, **platform);
    }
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
