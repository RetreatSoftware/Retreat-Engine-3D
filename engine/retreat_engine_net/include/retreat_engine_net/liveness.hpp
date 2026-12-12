// When to send a heartbeat and when to give a connection up. Pure: the caller passes the time, so tests choose it.
// Times are milliseconds of any steady clock.
#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace retreat::engine_net {

// A heartbeat is the single byte 0 on the unreliable channel; no wire message starts with 0 (wire.hpp). The
// transport sends and swallows it: it never reaches the game.
inline constexpr std::array<std::uint8_t, 1> heartbeat_message{0};
inline constexpr std::int64_t heartbeat_interval_ms = 500;
// As the Rust build's QUIC idle timeout. A clean close is seen at once; this is for a peer that vanished, and it
// is long so that a network outage of 20 s or a long frame does not end a match.
inline constexpr std::int64_t default_idle_timeout_ms = 30'000;
// A gap between two polls longer than this means this process stalled: its own stall is not the peer's silence.
inline constexpr std::int64_t stall_gap_ms = 1'000;

[[nodiscard]] inline bool is_heartbeat(std::span<const std::uint8_t> bytes) {
    return bytes.size() == 1 && bytes[0] == 0;
}

class LivenessTracker {
public:
    LivenessTracker(std::int64_t now_ms, std::int64_t idle_timeout_ms)
        : idle_timeout_ms_(idle_timeout_ms), heard_ms_(now_ms), sent_ms_(now_ms), polled_ms_(now_ms) {}

    void heard(std::int64_t at_ms) {
        heard_ms_ = at_ms > heard_ms_ ? at_ms : heard_ms_;
    }
    void sent(std::int64_t now_ms) {
        sent_ms_ = now_ms;
    }
    [[nodiscard]] bool heartbeat_due(std::int64_t now_ms) const {
        return now_ms - sent_ms_ >= heartbeat_interval_ms;
    }
    // Call once per poll, after what arrived was reported with `heard`. True: give the connection up.
    [[nodiscard]] bool poll_timed_out(std::int64_t now_ms) {
        if (now_ms - polled_ms_ > stall_gap_ms) {
            heard(now_ms);
        }
        polled_ms_ = now_ms;
        return now_ms - heard_ms_ > idle_timeout_ms_;
    }

private:
    std::int64_t idle_timeout_ms_;
    std::int64_t heard_ms_;
    std::int64_t sent_ms_;
    std::int64_t polled_ms_;
};

}  // namespace retreat::engine_net
