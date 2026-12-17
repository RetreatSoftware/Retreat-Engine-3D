// Inputs are repeated until the server has them (port of net/input_resend.rs).
//
// The unreliable channel loses messages: sending each tick's input once lost one-shot requests (`chest.open`) for
// good. So every input with command lines gets the next number (`seq`, from 1) and is kept until acknowledged; each
// Input message carries a run of consecutive kept inputs, as many as fit input_message_budget_bytes. The server
// passes inputs on strictly in number order, each once. Consecutive messages carry consecutive runs (the sweep), so
// a backlog larger than one message goes out within a few messages instead of the same oldest run every time.
// Inputs without lines (most ticks) are not kept: the message's own tick still reports timing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <map>
#include <string>
#include <vector>

#include "retreat_engine_netcore/messages.hpp"

namespace retreat::engine_netcore {

// Most bytes of an encoded Input message: below the transport's unreliable limit (one SCTP packet).
inline constexpr std::size_t input_message_budget_bytes = 1100;

// How far beyond its acknowledged inputs the server holds inputs that came before an earlier one.
inline constexpr std::uint64_t max_held_inputs = 512;

// The client's inputs the server has not acknowledged yet.
class UnacknowledgedInputs {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    // Keeps the input of `tick` until acknowledged (nothing to keep without lines). An input that cannot fit one
    // message on its own is dropped; the error says so and it gets no number.
    [[nodiscard]] std::expected<void, std::string> push(std::uint64_t tick, std::vector<std::string> lines);

    // The server has every input up to number `received`.
    void acknowledge(std::uint64_t received);

    [[nodiscard]] std::size_t size() const {
        return entries_.size();
    }
    [[nodiscard]] bool empty() const {
        return entries_.empty();
    }
    [[nodiscard]] std::uint64_t too_large_dropped() const {
        return too_large_dropped_;
    }

    // The Input message of client tick `tick`: the run of kept inputs where the sweep stands.
    [[nodiscard]] Input message(std::uint64_t tick);

    // Entry bytes sent again, after the first message that carried the entry: the price of repeating until
    // acknowledged, which grows with how late the acknowledgements are (a loaded server, a slow link).
    [[nodiscard]] std::uint64_t repeated_bytes() const {
        return repeated_bytes_;
    }

private:
    struct Kept {
        InputEntry entry;
        std::size_t bytes = 0;  // measured once, so a message is built in one pass
        bool sent = false;      // carried by a message already
    };

    std::deque<Kept> entries_;
    std::uint64_t newest_ = 0;
    std::uint64_t acknowledged_ = 0;
    std::uint64_t next_to_send_ = 0;  // 0: the oldest kept
    std::uint64_t too_large_dropped_ = 0;
    std::uint64_t repeated_bytes_ = 0;
};

// Encoded bytes of an Input message of `tick` and `newest` with `count` entries taking `entries_bytes`.
[[nodiscard]] std::size_t input_message_bytes(std::uint64_t tick, std::uint64_t newest, std::size_t count,
                                              std::size_t entries_bytes);

struct TakenInputs {
    std::vector<InputEntry> fresh;
    // How many of them a message of a later tick carried (their own was lost or is late).
    std::uint64_t recovered = 0;
};

// What the server has received from one connection.
class ReceivedInputs {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    // The inputs of a message that are next in number order, with the held ones they unblock, each once.
    [[nodiscard]] TakenInputs take_new(std::uint64_t message_tick, std::vector<InputEntry> entries);

    [[nodiscard]] bool has_all(std::uint64_t newest) const {
        return through_ >= newest;
    }
    // Every input up to this number has been passed on; sent back with every state.
    [[nodiscard]] std::uint64_t through() const {
        return through_;
    }
    [[nodiscard]] std::size_t held_count() const {
        return held_.size();
    }

private:
    std::uint64_t through_ = 0;
    std::map<std::uint64_t, InputEntry> held_;
};

}  // namespace retreat::engine_netcore
