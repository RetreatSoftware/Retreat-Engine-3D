// How long the server takes to simulate one tick (port of net/tick_time.rs): wall-clock time from the start of its
// tick (before inputs run) to the end (after the state went out), in three parts: inputs, simulation, send. At 64 Hz
// a tick has tick_budget_ms. Measurement only: nothing here may influence the simulation.
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

namespace retreat::engine_netcore {

inline constexpr double tick_budget_ms = 1000.0 / 64.0;
// How many of the newest ticks the "recent" numbers cover (10 s at 64 Hz).
inline constexpr std::size_t recent_ticks = 640;

// What TickTimes::summary reports, in milliseconds.
struct TickTimeSummary {
    std::uint64_t ticks = 0;
    double avg_ms = 0.0;
    double max_ms = 0.0;
    double recent_avg_ms = 0.0;
    double recent_max_ms = 0.0;
    std::uint64_t over_budget = 0;            // ticks longer than tick_budget_ms
    std::array<double, 3> recent_parts_ms{};  // recent average of inputs, simulation, send
};

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::deque allocates when moved
class TickTimes {
public:
    using Parts = std::array<std::chrono::nanoseconds, 3>;

    // The tick starts now (its inputs part).
    void start();
    // The running part ends now and the next begins.
    void next_part();
    // The tick that started last ends now (nothing when none started).
    void finish();
    // Counts one tick whose parts took `parts`.
    void record(const Parts& parts);
    [[nodiscard]] TickTimeSummary summary() const;

private:
    using Clock = std::chrono::steady_clock;

    std::uint64_t ticks_ = 0;
    std::chrono::nanoseconds total_{};
    std::chrono::nanoseconds max_{};
    std::uint64_t over_budget_ = 0;
    std::deque<Parts> recent_;
    Parts parts_{};
    std::size_t part_ = 0;
    std::optional<Clock::time_point> part_started_;
};

}  // namespace retreat::engine_netcore
