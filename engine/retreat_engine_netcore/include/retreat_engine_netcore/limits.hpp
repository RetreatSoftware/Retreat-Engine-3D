// The server's limits and the per-connection guard that enforces them (port of net/limits.rs; no World, no
// transport). ServerLimits is the one source of truth for every number of the server hardening.
//
// Rates allow bursts: datagrams and inputs each fill a bucket that holds a burst and refills at a rate per window,
// so an honest client that stalls and catches up is never refused, and a flood gets no more than burst plus rate.
// Repeat offenders: every refusal of content is a violation; violations_before_mute of them inside one window mute
// the connection (datagrams dropped unread) and the mutes_before_disconnect'th mute disconnects it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "retreat_engine_net/transport.hpp"
#include "retreat_engine_netcore/messages.hpp"

namespace retreat::engine_netcore {

// The defaults suit the 64 Hz fixed tick.
struct ServerLimits {
    std::uint64_t rate_window_ticks = 64;          // 64 = one second
    std::uint32_t max_datagrams_per_window = 384;  // four times steady play
    std::uint32_t max_datagram_burst = 1536;
    std::uint32_t max_inputs_per_window = 256;
    std::uint32_t max_input_burst = 1024;  // sixteen seconds of play
    std::size_t max_datagram_bytes = engine_net::max_unreliable_message_bytes;
    std::size_t max_lines_per_input = 16;
    std::size_t max_line_bytes = 256;
    std::size_t max_token_bytes = 512;
    std::uint64_t max_ticks_ahead = 512;  // the rollback window
    // Older inputs are dropped and counted but are no violation: a slow client falls behind without being abusive.
    std::uint64_t max_ticks_behind = 4096;
    std::uint32_t violations_before_mute = 16;
    std::uint64_t mute_ticks = 128;
    std::uint32_t mutes_before_disconnect = 3;
    std::size_t max_connections = 64;
    std::uint64_t join_timeout_ticks = 3840;
};

// Why the server refused a datagram or an input. Each has a counter in ServerStats.
enum class Refusal : std::uint8_t {
    Muted,
    DatagramTooLarge,
    DatagramRate,
    InputRate,
    Undecodable,
    InputShape,
    InputTick,
    InputTooOld,
    TokenTooLong,
    WrongChannel,  // a client used the reliable channel, which would bypass the datagram limits
};

enum class VerdictKind : std::uint8_t { Accept, Refuse, Disconnect };

struct Verdict {
    VerdictKind kind = VerdictKind::Accept;
    Refusal refusal = Refusal::Muted;  // meaningful unless kind is Accept

    bool operator==(const Verdict&) const = default;
};

// A rate limit that allows bursts.
class Bucket {
public:
    explicit Bucket(std::uint64_t tick = 0) : refilled_at_(tick) {}

    // Takes one item at `tick`; false when `burst` are in use (refilled at `per_window`).
    [[nodiscard]] bool take(std::uint64_t tick, std::uint64_t window, std::uint32_t per_window, std::uint32_t burst);

private:
    std::uint64_t used_ = 0;  // in units of one window per item, so a tick refills whole units
    std::uint64_t refilled_at_ = 0;
};

// One connection's counters.
class ConnectionGuard {
public:
    explicit ConnectionGuard(std::uint64_t tick = 0) : window_start_(tick), datagrams_(tick), inputs_(tick) {}

    [[nodiscard]] std::uint32_t mutes() const {
        return mutes_;
    }
    [[nodiscard]] bool is_muted(std::uint64_t tick) const {
        return tick < muted_until_;
    }
    // Looks at a datagram of `length` bytes that arrived at `tick`, before decoding it.
    [[nodiscard]] Verdict admit_datagram(const ServerLimits& limits, std::uint64_t tick, std::size_t length);
    // Counts one decoded Input message against the input rate.
    [[nodiscard]] Verdict admit_input(const ServerLimits& limits, std::uint64_t tick);
    // Records a violation found while handling an accepted datagram.
    [[nodiscard]] Verdict violation(const ServerLimits& limits, std::uint64_t tick, Refusal refusal);

private:
    std::uint64_t window_start_ = 0;
    Bucket datagrams_;
    Bucket inputs_;
    std::uint32_t violations_ = 0;
    std::uint64_t muted_until_ = 0;
    std::uint32_t mutes_ = 0;
};

// InputShape when one tick's lines are too many or too long.
[[nodiscard]] std::optional<Refusal> check_input_shape(const ServerLimits& limits, std::span<const std::string> lines);
// InputTick when a message's inputs are not consecutive numbers from 1 up in ascending tick order, or one is later
// than the message's tick or numbered above its newest: an honest client never sends that.
[[nodiscard]] std::optional<Refusal> check_entry_ticks(std::uint64_t message_tick, std::uint64_t newest,
                                                       std::span<const InputEntry> entries);
// Why an input's content is refused: its shape, or a tick too far from `next_tick`.
[[nodiscard]] std::optional<Refusal> check_input_content(const ServerLimits& limits, std::uint64_t next_tick,
                                                         std::uint64_t tick, std::span<const std::string> lines);

}  // namespace retreat::engine_netcore
