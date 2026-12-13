#include "retreat_engine_netcore/limits.hpp"

#include <algorithm>
#include <limits>

namespace retreat::engine_netcore {
namespace {

constexpr std::uint64_t max_u64 = std::numeric_limits<std::uint64_t>::max();

std::uint64_t saturating_add(std::uint64_t left, std::uint64_t right) {
    return left > max_u64 - right ? max_u64 : left + right;
}

std::uint64_t saturating_multiply(std::uint64_t left, std::uint64_t right) {
    return right != 0 && left > max_u64 / right ? max_u64 : left * right;
}

Verdict accept() {
    return Verdict{.kind = VerdictKind::Accept, .refusal = Refusal::Muted};
}

}  // namespace

bool Bucket::take(std::uint64_t tick, std::uint64_t window, std::uint32_t per_window, std::uint32_t burst) {
    window = std::max<std::uint64_t>(window, 1);
    const std::uint64_t elapsed = tick > refilled_at_ ? tick - refilled_at_ : 0;
    refilled_at_ = std::max(refilled_at_, tick);
    const std::uint64_t refill = saturating_multiply(elapsed, per_window);
    used_ = used_ > refill ? used_ - refill : 0;
    const std::uint64_t wanted = saturating_add(used_, window);
    const bool fits = wanted <= saturating_multiply(burst, window);
    if (fits) {
        used_ = wanted;
    }
    return fits;
}

Verdict ConnectionGuard::admit_datagram(const ServerLimits& limits, std::uint64_t tick, std::size_t length) {
    if (tick >= window_start_ + std::max<std::uint64_t>(limits.rate_window_ticks, 1)) {
        window_start_ = tick;
        violations_ = 0;
    }
    if (is_muted(tick)) {
        return Verdict{.kind = VerdictKind::Refuse, .refusal = Refusal::Muted};
    }
    if (length > limits.max_datagram_bytes) {
        return violation(limits, tick, Refusal::DatagramTooLarge);
    }
    if (!datagrams_.take(tick, limits.rate_window_ticks, limits.max_datagrams_per_window, limits.max_datagram_burst)) {
        return violation(limits, tick, Refusal::DatagramRate);
    }
    return accept();
}

Verdict ConnectionGuard::admit_input(const ServerLimits& limits, std::uint64_t tick) {
    if (!inputs_.take(tick, limits.rate_window_ticks, limits.max_inputs_per_window, limits.max_input_burst)) {
        return violation(limits, tick, Refusal::InputRate);
    }
    return accept();
}

Verdict ConnectionGuard::violation(const ServerLimits& limits, std::uint64_t tick, Refusal refusal) {
    ++violations_;
    if (violations_ >= limits.violations_before_mute) {
        violations_ = 0;
        ++mutes_;
        muted_until_ = saturating_add(tick, limits.mute_ticks);
        if (mutes_ >= limits.mutes_before_disconnect) {
            return Verdict{.kind = VerdictKind::Disconnect, .refusal = refusal};
        }
    }
    return Verdict{.kind = VerdictKind::Refuse, .refusal = refusal};
}

std::optional<Refusal> check_input_shape(const ServerLimits& limits, std::span<const std::string> lines) {
    const bool long_line =
        std::ranges::any_of(lines, [&](const std::string& line) { return line.size() > limits.max_line_bytes; });
    if (lines.size() > limits.max_lines_per_input || long_line) {
        return Refusal::InputShape;
    }
    return std::nullopt;
}

std::optional<Refusal> check_entry_ticks(std::uint64_t message_tick, std::uint64_t newest,
                                         std::span<const InputEntry> entries) {
    if (entries.empty()) {
        return std::nullopt;
    }
    for (std::size_t index = 1; index < entries.size(); ++index) {
        const InputEntry& before = entries[index - 1];
        const InputEntry& after = entries[index];
        if (before.tick >= after.tick || after.seq != before.seq + 1) {
            return Refusal::InputTick;
        }
    }
    if (entries.front().seq < 1 || entries.back().tick > message_tick || entries.back().seq > newest) {
        return Refusal::InputTick;
    }
    return std::nullopt;
}

std::optional<Refusal> check_input_content(const ServerLimits& limits, std::uint64_t next_tick, std::uint64_t tick,
                                           std::span<const std::string> lines) {
    if (const std::optional<Refusal> refusal = check_input_shape(limits, lines)) {
        return refusal;
    }
    if (tick > saturating_add(next_tick, limits.max_ticks_ahead)) {
        return Refusal::InputTick;
    }
    if (saturating_add(tick, limits.max_ticks_behind) < next_tick) {
        return Refusal::InputTooOld;
    }
    return std::nullopt;
}

}  // namespace retreat::engine_netcore
