// The game server's own signaling endpoint (native only): `POST /rtc` takes an SDP offer and answers the SDP
// answer, over plain HTTP, and optionally serves a folder of files (the web build) from the same origin, so a page
// needs no CORS. A website page reaches the server through the website's relay instead (retreat_engine_site). With a
// web root, `GET /retreat-server.json` answers that this server is the page's own origin, whatever file is there.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>

#include "retreat_engine_net/webrtc_server.hpp"

namespace retreat::engine_net {

struct SignalingHttpConfig {
    // 0 picks a free port (see port()).
    std::uint16_t port = 0;
    std::string bind_address = "0.0.0.0";
    // Served at `/` when not empty.
    std::string web_root;
};

// An offer larger than this is refused.
inline constexpr std::size_t max_offer_bytes = std::size_t{16} * 1024;

// This computer's address on the local network (the one a route to the outside would use); nothing when it has none.
// No packet is sent.
[[nodiscard]] std::optional<std::string> detect_lan_address();

class SignalingHttpServer {
public:
    // `server` must outlive the result.
    [[nodiscard]] static std::expected<std::unique_ptr<SignalingHttpServer>, NetError> start(
        const SignalingHttpConfig& config, WebRtcServer& server);
    SignalingHttpServer(const SignalingHttpServer&) = delete;
    SignalingHttpServer& operator=(const SignalingHttpServer&) = delete;
    SignalingHttpServer(SignalingHttpServer&&) = delete;
    SignalingHttpServer& operator=(SignalingHttpServer&&) = delete;
    // Stops listening and waits for requests in progress.
    ~SignalingHttpServer();

    [[nodiscard]] std::uint16_t port() const;

private:
    struct Impl;
    explicit SignalingHttpServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace retreat::engine_net
