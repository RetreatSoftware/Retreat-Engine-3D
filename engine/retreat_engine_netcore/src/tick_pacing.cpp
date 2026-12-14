#include "retreat_engine_netcore/tick_pacing.hpp"

#include <algorithm>
#include <limits>

namespace retreat::engine_netcore {
namespace {

// The difference of two tick numbers, clamped: a damaged tick must not overflow.
std::int64_t slack_of(std::uint64_t tick, std::uint64_t next) {
    constexpr auto max = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (tick >= next) {
        return static_cast<std::int64_t>(std::min(tick - next, max));
    }
    return -static_cast<std::int64_t>(std::min(next - tick, max));
}

}  // namespace

void InputWindow::record(std::uint64_t next, std::uint64_t tick) {
    const std::int64_t slack = slack_of(tick, next);
    if (!report_.has_value()) {
        report_ = TimingReport{.slack = slack, .oldest_tick = tick};
        return;
    }
    report_->slack = std::min(report_->slack, slack);
    report_->oldest_tick = std::min(report_->oldest_tick, tick);
}

std::optional<TimingReport> InputWindow::take() {
    const std::optional<TimingReport> report = report_;
    report_.reset();
    return report;
}

std::uint64_t schedule_input(std::uint64_t next, std::uint64_t tick, std::uint64_t& spread_end) {
    if (tick >= next) {
        return std::max(tick, spread_end);
    }
    const std::uint64_t slot = spread_end >= next ? std::min(spread_end + 1, next + max_late_spread_ticks) : next;
    spread_end = slot;
    return slot;
}

float drain_time_scale(std::int64_t slack, std::int64_t goal) {
    // Only the sign and a bounded size matter, so the subtraction cannot overflow.
    constexpr std::int64_t bound = std::int64_t{1} << 40;
    const std::int64_t excess = std::max<std::int64_t>(
        std::clamp(slack, -bound, bound) - std::clamp(goal, -bound, bound) - drain_deadband_ticks, 0);
    return 1.0F - std::min(static_cast<float>(excess) * drain_per_excess_tick, max_slowdown);
}

void ClientPacing::on_report(const TimingReport& report) {
    const bool waiting = catch_up_ > 0 || jump_ > 0;
    if (waiting || report.oldest_tick <= ignore_through_) {
        return;
    }
    constexpr std::int64_t bound = std::int64_t{1} << 40;
    const std::int64_t slack = std::clamp(report.slack, -bound, bound);
    if (slack < -resync_behind_ticks) {
        time_scale_ = 1.0F;
        recent_slack_ = {};
        jump_ = static_cast<std::uint64_t>(target_slack_ticks - slack);
        return;
    }
    std::int64_t goal = target_slack_ticks + cushion_;
    // Late, or about to be late again.
    const bool late = slack < 0 || (cushion_ > 0 && slack < goal / 2);
    if (late) {
        // Losing time: keep more room.
        const std::int64_t step = std::min((goal - slack) / 2, max_cushion_step_ticks);
        cushion_ = std::min(cushion_ + step, max_cushion_ticks);
    }
    if (late || slack < goal - drain_deadband_ticks) {
        calm_reports_ = 0;
    } else if (++calm_reports_ >= calm_reports_per_cushion_decay) {
        calm_reports_ = 0;
        // A quarter at a time (at least one tick), so a large cushion is gone in seconds.
        cushion_ -= (cushion_ + 3) / 4;
    }
    goal = target_slack_ticks + cushion_;
    if (late) {
        recent_slack_ = {};
    } else {
        std::ranges::rotate(recent_slack_, recent_slack_.end() - 1);
        recent_slack_[0] = slack;
    }
    std::optional<std::int64_t> spare = recent_slack_[0];
    for (const std::optional<std::int64_t>& one : recent_slack_) {
        if (!one.has_value() || !spare.has_value()) {
            spare.reset();
            break;
        }
        spare = std::min(*spare, *one);
    }
    time_scale_ = spare.has_value() ? drain_time_scale(*spare, goal) : 1.0F;
    if (late) {
        catch_up_ =
            std::min(static_cast<std::uint64_t>(goal > slack ? goal - slack : slack - goal), max_catch_up_ticks);
    }
}

void ClientPacing::adjusted(std::uint64_t tick) {
    catch_up_ = 0;
    jump_ = 0;
    ignore_through_ = tick;
}

}  // namespace retreat::engine_netcore
