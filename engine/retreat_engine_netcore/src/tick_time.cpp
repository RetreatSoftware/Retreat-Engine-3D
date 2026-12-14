#include "retreat_engine_netcore/tick_time.hpp"

#include <algorithm>
#include <numeric>

namespace retreat::engine_netcore {
namespace {

double to_ms(std::chrono::nanoseconds duration) {
    return static_cast<double>(duration.count()) / 1.0e6;
}

std::chrono::nanoseconds sum_of(const TickTimes::Parts& parts) {
    return parts[0] + parts[1] + parts[2];
}

}  // namespace

void TickTimes::start() {
    parts_ = {};
    part_ = 0;
    part_started_ = Clock::now();
}

void TickTimes::next_part() {
    if (part_started_.has_value()) {
        const Clock::time_point now = Clock::now();
        parts_.at(part_) += now - *part_started_;
        part_ = std::min<std::size_t>(part_ + 1, parts_.size() - 1);
        part_started_ = now;
    }
}

void TickTimes::finish() {
    if (part_started_.has_value()) {
        parts_.at(part_) += Clock::now() - *part_started_;
        part_started_.reset();
        record(parts_);
    }
}

void TickTimes::record(const Parts& parts) {
    const std::chrono::nanoseconds took = sum_of(parts);
    ++ticks_;
    total_ += took;
    max_ = std::max(max_, took);
    over_budget_ += to_ms(took) > tick_budget_ms ? 1U : 0U;
    recent_.push_back(parts);
    while (recent_.size() > recent_ticks) {
        recent_.pop_front();
    }
}

TickTimeSummary TickTimes::summary() const {
    TickTimeSummary summary;
    summary.ticks = ticks_;
    summary.avg_ms = ticks_ == 0 ? 0.0 : to_ms(total_) / static_cast<double>(ticks_);
    summary.max_ms = to_ms(max_);
    summary.over_budget = over_budget_;
    if (recent_.empty()) {
        return summary;
    }
    const auto count = static_cast<double>(recent_.size());
    for (const Parts& parts : recent_) {
        summary.recent_max_ms = std::max(summary.recent_max_ms, to_ms(sum_of(parts)));
        for (std::size_t index = 0; index < parts.size(); ++index) {
            summary.recent_parts_ms.at(index) += to_ms(parts.at(index)) / count;
        }
    }
    summary.recent_avg_ms = std::accumulate(summary.recent_parts_ms.begin(), summary.recent_parts_ms.end(), 0.0);
    return summary;
}

}  // namespace retreat::engine_netcore
