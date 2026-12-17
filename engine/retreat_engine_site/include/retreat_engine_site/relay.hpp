// The game server's one outbound connection to the website (WebSocket, libcurl) for connection setup: registers the
// server, answers browsers' WebRTC offers, reconnects with backoff. Runs on its own thread; a website outage stops
// only new joins, never a tick or a running match.
#pragma once

#include <chrono>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "retreat_engine_site/platform_api.hpp"

namespace retreat::engine_site {

struct RelayConfig {
    PlatformConfig platform;
    // 32 hex digits, the same for the whole run, so a reconnect keeps the server id the page already has.
    std::string nonce;
    // The SDP answer to an offer, or why there is none. Called on the relay thread; may block for seconds.
    std::function<std::expected<std::string, std::string>(std::string_view offer_sdp)> answer;
    // Called on the relay thread after each registration.
    std::function<void(const std::string& server_id)> registered;
    // Multiplies the wait before a reconnect (1 s doubling to 10 s); tests make it small, a game leaves it 1.
    double backoff_scale = 1.0;
    // How long the relay thread waits on its socket before it looks again at whether it must stop: the most that
    // destroying the client waits. A game leaves it; tests make it small.
    std::chrono::milliseconds poll_interval{100};
};

class RelayClient {
public:
    explicit RelayClient(RelayConfig config);
    RelayClient(const RelayClient&) = delete;
    RelayClient& operator=(const RelayClient&) = delete;
    RelayClient(RelayClient&&) = delete;
    RelayClient& operator=(RelayClient&&) = delete;
    // Closes the socket with a close frame and joins the thread.
    ~RelayClient();

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

// 32 random hex digits.
[[nodiscard]] std::string new_relay_nonce();

}  // namespace retreat::engine_site
