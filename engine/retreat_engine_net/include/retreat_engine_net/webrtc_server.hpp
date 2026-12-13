// The WebRTC game server (native only): data channels to any number of clients on one UDP port (libdatachannel).
// It does no signaling itself: whoever carries a client's SDP offer here calls `accept_offer` and hands the answer
// back (signaling_http.hpp now; the website relay with task N6).
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>

#include "retreat_engine_net/liveness.hpp"
#include "retreat_engine_net/transport.hpp"

namespace retreat::engine_net {

enum class NetErrorCode : std::uint8_t {
    Port,      // the socket could not be opened
    BadOffer,  // the offer is not usable SDP
    Busy,      // too many connections, or handshakes not finished yet
    Timeout,   // the answer was not ready in time
};

struct NetError {
    NetErrorCode code = NetErrorCode::Port;
    std::string message;
};

struct WebRtcServerConfig {
    // 0 picks a free port (see udp_port()). The port is bound by `start` and held until the server is destroyed.
    std::uint16_t udp_port = 0;
    // Empty: every network card. Tests and checks use 127.0.0.1.
    std::string bind_address;
    std::size_t max_connections = 64;
    // Offers answered whose channels are not open yet; each costs a DTLS handshake.
    std::size_t max_pending = 16;
    std::int64_t handshake_timeout_ms = 10'000;
    std::int64_t idle_timeout_ms = default_idle_timeout_ms;
};

class WebRtcServer : public ServerTransport {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<WebRtcServer>, NetError> start(const WebRtcServerConfig& config);

    // The SDP answer (with this server's addresses) for a client's offer. Callable from any thread.
    [[nodiscard]] virtual std::expected<std::string, NetError> accept_offer(std::string_view offer_sdp) = 0;
    [[nodiscard]] virtual std::uint16_t udp_port() const = 0;
};

}  // namespace retreat::engine_net
