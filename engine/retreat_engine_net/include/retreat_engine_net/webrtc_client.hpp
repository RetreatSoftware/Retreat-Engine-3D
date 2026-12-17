// The WebRTC client: libdatachannel natively (src/webrtc_client.cpp), the browser's own RTCPeerConnection on the
// web (src/web_client.cpp). Both post their SDP offer to `<signaling_url>/rtc` and read the answer.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "retreat_engine_net/liveness.hpp"
#include "retreat_engine_net/transport.hpp"

namespace retreat::engine_net {

struct WebRtcClientConfig {
    // `http://host:port` (`https://` on the web only: the native client has no TLS yet). Web only: empty means the
    // page's own origin.
    std::string signaling_url;
    std::int64_t handshake_timeout_ms = 15'000;
    std::int64_t idle_timeout_ms = default_idle_timeout_ms;
    // A server that is busy (503) or did not accept the connection is asked again after this long (tests make it
    // small; a game leaves it).
    std::int64_t retry_wait_ms = 200;
};

// Connects at once, without blocking; the outcome arrives from `poll`. Wrap in a DeferredClientTransport to connect
// later.
[[nodiscard]] std::unique_ptr<ClientTransport> connect_webrtc(const WebRtcClientConfig& config);

}  // namespace retreat::engine_net
