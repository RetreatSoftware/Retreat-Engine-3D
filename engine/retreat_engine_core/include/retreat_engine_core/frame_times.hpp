// The wall-clock duration of the most recent frames (port of `perf.rs` FrameTimes), for `perf.frame_time` and
// `assert.frame_time_below`. Pure: the caller measures.
#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <numeric>
#include <optional>

namespace retreat::engine_core {

/// How many recent frames `perf.frame_time` looks at.
inline constexpr std::size_t frame_time_window = 60;
/// `assert.frame_time_below` refuses to judge on fewer.
inline constexpr std::size_t min_frames_for_assert = 10;

struct FrameTimeSummary {
    std::size_t frames = 0;
    double average_ms = 0.0;
    double max_ms = 0.0;
};

struct FrameTimes {                  // NOLINT(bugprone-exception-escape): the implicit move of std::deque may allocate
    std::deque<double> recent_ms{};  // oldest first

    void record(double milliseconds) {
        recent_ms.push_back(milliseconds);
        while (recent_ms.size() > frame_time_window) {
            recent_ms.pop_front();
        }
    }
    /// Nothing before the first frame.
    [[nodiscard]] std::optional<FrameTimeSummary> summary() const {
        if (recent_ms.empty()) {
            return std::nullopt;
        }
        return FrameTimeSummary{.frames = recent_ms.size(),
                                .average_ms = std::accumulate(recent_ms.begin(), recent_ms.end(), 0.0) /
                                              static_cast<double>(recent_ms.size()),
                                .max_ms = *std::ranges::max_element(recent_ms)};
    }
};

}  // namespace retreat::engine_core
