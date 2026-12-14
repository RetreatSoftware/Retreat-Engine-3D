// Keeping a client's tick number just far enough ahead of the server, for the whole game (port of
// net/tick_pacing.rs). Everything here is pure and every number is here.
//
// The lead is delay: an input for tick N waits in the server until tick N. The handshake only guesses it, and a slow
// renderer, a drifting clock or a longer round trip would make inputs late. So it is corrected both ways: the server
// keeps each client's smallest slack per window (input tick minus its next tick; negative is late) and reports it;
// the client runs extra ticks when late, slows its clock for lead it does not need, and jumps when hopelessly
// behind; the server runs inputs that still arrive late one per tick (schedule_input).
//
// Latency budget (localhost or a quiet LAN, steady play): an input waits at most target_slack_ticks +
// drain_deadband_ticks in the server and another player sees the action within local_latency_budget_ms.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace retreat::engine_netcore {

// The server reports a client's slack this often.
inline constexpr std::uint64_t timing_interval_ticks = 8;
// Slack a late client aims for.
inline constexpr std::int64_t target_slack_ticks = 2;
// Slack above the goal that is left alone: frames and the server's own tick make it jitter.
inline constexpr std::int64_t drain_deadband_ticks = 2;
// Lead above the goal and the deadband slows the clock by this fraction per tick.
inline constexpr float drain_per_excess_tick = 1.0F / 64.0F;
// The clock never slows by more than this fraction.
inline constexpr float max_slowdown = 0.5F;
// Most extra lead a client that keeps falling behind aims for, on top of the target.
inline constexpr std::int64_t max_cushion_ticks = 64;
// One late report adds at most this much cushion.
inline constexpr std::int64_t max_cushion_step_ticks = 6;
// After this many calm reports in a row the cushion shrinks by a quarter.
inline constexpr std::uint32_t calm_reports_per_cushion_decay = 4;
// The clock slows only for lead that this many reports in a row all had to spare.
inline constexpr std::size_t drain_window_reports = 4;
// Longest time from a player seeing their own action to another seeing it, on localhost in steady play.
inline constexpr std::uint64_t local_latency_budget_ms = 220;
// Most ticks a client runs at once to catch up (one report).
inline constexpr std::uint64_t max_catch_up_ticks = 64;
// A client later than this does not replay the gap: it jumps its tick number.
inline constexpr std::int64_t resync_behind_ticks = 256;
// Late inputs are spread over at most this many ticks after the server's next one.
inline constexpr std::uint64_t max_late_spread_ticks = 32;

// What the server measured for one client since its last report.
struct TimingReport {
    std::int64_t slack = 0;         // the smallest of the window
    std::uint64_t oldest_tick = 0;  // the oldest input tick of the window

    bool operator==(const TimingReport&) const = default;
};

// The server's collector for one client.
class InputWindow {
public:
    // An input for `tick` arrived when `next` was the next tick to run.
    void record(std::uint64_t next, std::uint64_t tick);
    // The window's report, if any input arrived, and starts a new window.
    [[nodiscard]] std::optional<TimingReport> take();

private:
    std::optional<TimingReport> report_;
};

// The tick a server runs an input on. `spread_end` is per client: the tick of the last late input it scheduled.
// On-time inputs run on their tick, but never before late ones that came first.
[[nodiscard]] std::uint64_t schedule_input(std::uint64_t next, std::uint64_t tick, std::uint64_t& spread_end);

// The clock speed that drains the lead a client does not need: 1 within the deadband above `goal`, slower the
// further `slack` is beyond it.
[[nodiscard]] float drain_time_scale(std::int64_t slack, std::int64_t goal);

// The client's pacing state.
class ClientPacing {
public:
    void on_report(const TimingReport& report);
    // The client ran the ticks asked for and is now at `tick`.
    void adjusted(std::uint64_t tick);

    // Speed of the client's clock: 1, or below while it drains lead.
    [[nodiscard]] float time_scale() const {
        return time_scale_;
    }
    // Ticks to run now, on top of the clock's.
    [[nodiscard]] std::uint64_t catch_up() const {
        return catch_up_;
    }
    // Ticks to add to the tick number without simulating them.
    [[nodiscard]] std::uint64_t jump() const {
        return jump_;
    }
    [[nodiscard]] std::int64_t cushion() const {
        return cushion_;
    }

private:
    float time_scale_ = 1.0F;
    std::uint64_t catch_up_ = 0;
    std::uint64_t jump_ = 0;
    std::int64_t cushion_ = 0;
    std::uint32_t calm_reports_ = 0;
    // The slack of the latest reports since the client was last late, newest first.
    std::array<std::optional<std::int64_t>, drain_window_reports> recent_slack_{};
    // Reports about inputs up to this tick were measured before the last adjustment.
    std::uint64_t ignore_through_ = 0;
};

}  // namespace retreat::engine_netcore
