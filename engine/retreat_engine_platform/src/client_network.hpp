// The client half of install_network, the same natively and in the browser.
#pragma once

#include <cstdint>
#include <random>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_core/launch_options.hpp"
#include "retreat_engine_net/webrtc_client.hpp"
#include "retreat_engine_netcore/client.hpp"

namespace retreat::engine_platform {

// Safety margin (ticks) a `--connect` client adds to the measured round trip, as in the Rust build.
inline constexpr std::int64_t client_margin_ticks = 6;

inline void install_webrtc_client(engine_api::App& app, const engine_core::LaunchOptions& options) {
    const engine_net::WebRtcClientConfig transport{
        .signaling_url = options.net.url,
        .handshake_timeout_ms = engine_net::WebRtcClientConfig{}.handshake_timeout_ms,
        .idle_timeout_ms = engine_net::default_idle_timeout_ms};
    engine_netcore::ClientConfig config;
    // Tells this client's Welcome from another's and proves a reconnect is the same client (a secret, so random);
    // not simulation state.
    std::random_device random;
    config.nonce = (std::uint64_t{random()} << 32U) | random();
    config.token = options.identity_token;
    config.margin_ticks = client_margin_ticks;
    config.takes_server_values = options.bots.has_value();
    // NOLINTNEXTLINE(bugprone-exception-escape): copying the captured URL may allocate
    engine_netcore::install_client(app, config, [transport] { return engine_net::connect_webrtc(transport); });
}

}  // namespace retreat::engine_platform
