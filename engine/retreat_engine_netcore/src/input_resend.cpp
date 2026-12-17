#include "retreat_engine_netcore/input_resend.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace retreat::engine_netcore {
namespace {

std::size_t varint_bytes(std::uint64_t value) {
    std::size_t count = 1;
    while (value >= 0x80) {
        value >>= 7;
        ++count;
    }
    return count;
}

std::string quoted_lines(const std::vector<std::string>& lines) {
    std::string text = "[";
    for (const std::string& line : lines) {
        text += std::format("{}\"{}\"", text.size() > 1 ? ", " : "", line);
    }
    return text + "]";
}

}  // namespace

std::size_t input_message_bytes(std::uint64_t tick, std::uint64_t newest, std::size_t count,
                                std::size_t entries_bytes) {
    const std::size_t empty = encode_client_message(Input{.tick = tick, .newest = newest, .entries = {}}).size();
    return empty - varint_bytes(0) + varint_bytes(count) + entries_bytes;
}

std::expected<void, std::string> UnacknowledgedInputs::push(std::uint64_t tick, std::vector<std::string> lines) {
    if (lines.empty()) {
        return {};
    }
    InputEntry entry{.seq = newest_ + 1, .tick = tick, .lines = std::move(lines)};
    const std::size_t bytes = encoded_entry_bytes(entry);
    const std::size_t alone = input_message_bytes(tick, entry.seq, 1, bytes);
    if (alone > input_message_budget_bytes) {
        ++too_large_dropped_;
        return std::unexpected(std::format(
            "the input of tick {} takes {} bytes, more than one datagram carries ({}); its lines are not sent: {}",
            tick, alone, input_message_budget_bytes, quoted_lines(entry.lines)));
    }
    newest_ = entry.seq;
    entries_.push_back(Kept{.entry = std::move(entry), .bytes = bytes});
    return {};
}

void UnacknowledgedInputs::acknowledge(std::uint64_t received) {
    acknowledged_ = std::max(acknowledged_, std::min(received, newest_));
    while (!entries_.empty() && entries_.front().entry.seq <= acknowledged_) {
        entries_.pop_front();
    }
}

Input UnacknowledgedInputs::message(std::uint64_t tick) {
    std::size_t start = 0;
    while (start < entries_.size() && entries_[start].entry.seq < next_to_send_) {
        ++start;
    }
    if (start == entries_.size()) {
        start = 0;
    }
    Input input{.tick = tick, .newest = newest_, .entries = {}};
    std::size_t bytes = 0;
    for (std::size_t index = start; index < entries_.size(); ++index) {
        Kept& kept = entries_[index];
        if (input_message_bytes(tick, newest_, input.entries.size() + 1, bytes + kept.bytes) >
            input_message_budget_bytes) {
            break;
        }
        bytes += kept.bytes;
        if (kept.sent) {
            repeated_bytes_ += kept.bytes;
        }
        kept.sent = true;
        input.entries.push_back(kept.entry);
    }
    // A run that reached the newest input ends the sweep: the next message starts at the oldest kept one.
    const bool more = !input.entries.empty() && input.entries.back().seq < newest_;
    next_to_send_ = more ? input.entries.back().seq + 1 : 0;
    return input;
}

TakenInputs ReceivedInputs::take_new(std::uint64_t message_tick, std::vector<InputEntry> entries) {
    for (InputEntry& entry : entries) {
        if (entry.seq > through_ && entry.seq - through_ <= max_held_inputs) {
            const std::uint64_t seq = entry.seq;
            held_.insert_or_assign(seq, std::move(entry));
        }
    }
    TakenInputs taken;
    for (auto next = held_.find(through_ + 1); next != held_.end(); next = held_.find(through_ + 1)) {
        through_ = next->first;
        if (next->second.tick < message_tick) {
            ++taken.recovered;
        }
        taken.fresh.push_back(std::move(next->second));
        held_.erase(next);
    }
    return taken;
}

}  // namespace retreat::engine_netcore
