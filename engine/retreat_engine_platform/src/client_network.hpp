// The client half of install_network, the same natively and in the browser.
#pragma once

#include <chrono>
#include <cstdint>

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
    // Only tells this client's Welcome from another's; not simulation state.
    config.nonce = static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    config.token = options.identity_token;
    config.margin_ticks = client_margin_ticks;
    // NOLINTNEXTLINE(bugprone-exception-escape): copying the captured URL may allocate
    engine_netcore::install_client(app, config, [transport] { return engine_net::connect_webrtc(transport); });
}

}  // namespace retreat::engine_platform
