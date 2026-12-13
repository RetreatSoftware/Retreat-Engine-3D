// The relay protocol as data: the game server's WebSocket to the website, over which browsers' WebRTC offers arrive
// and answers leave. The website's side is Retreat-Website's relay. JSON text messages:
//   site -> server  {"type":"registered","server_id":"<32 hex>"}
//                   {"type":"offer","request_id":n,"sdp":"...","timeout_ms":n}
//   server -> site  {"type":"answer","request_id":n,"sdp":"..."}
//                   {"type":"refuse","request_id":n,"status":503,"message":"..."}
#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <variant>

namespace retreat::engine_site {

struct RelayRegistered {
    std::string server_id;
};
struct RelayOffer {
    std::int64_t request_id = 0;
    std::string sdp;
    // How long the website still waits for the answer, from when the offer was sent.
    std::chrono::milliseconds timeout{0};
};
using RelayMessage = std::variant<RelayRegistered, RelayOffer>;

[[nodiscard]] std::expected<RelayMessage, std::string> parse_relay_message(std::string_view text);
[[nodiscard]] std::string relay_answer(std::int64_t request_id, std::string_view sdp);
[[nodiscard]] std::string relay_refusal(std::int64_t request_id, int status, std::string_view message);

// The relay's WebSocket URL: the platform URL with ws/wss, and the run's nonce.
[[nodiscard]] std::string relay_url(std::string_view base_url, std::string_view nonce);
// A server id or nonce: 32 lowercase hex digits.
[[nodiscard]] bool is_relay_id(std::string_view id);
// The wait before the next connect after `failures` failed ones: 1 s doubling to 10 s, `jitter` in [0, 1) spreads it
// over the whole interval.
[[nodiscard]] std::chrono::milliseconds relay_backoff(std::uint32_t failures, double jitter);

}  // namespace retreat::engine_site
