// One direction of a simulated network link between two machines in one process, measured in fixed ticks
// (1 tick = 1/64 s). Port of the Rust `net/link.rs`; the harness tests run on it. Loss and jitter come from a
// seeded RetreatRng, so a test run is reproducible.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "retreat_coresdk_rng/rng.hpp"

namespace retreat::engine_net {

struct LinkConditions {
    // Ticks every message takes, one way.
    std::uint32_t latency_ticks = 0;
    // Each message takes up to this many extra ticks (uniformly 0..=jitter_ticks).
    std::uint32_t jitter_ticks = 0;
    // Chance, 0 to 1, that a message is lost.
    float loss = 0.0F;
};

// An unreliable link drops lost messages and lets a later one overtake an earlier one. A reliable link never
// loses and never reorders: each loss costs a retransmission delay instead (as SCTP does).
enum class LinkKind : std::uint8_t { Unreliable, Reliable };

template <typename T>
class SimulatedLink {
public:
    SimulatedLink(LinkKind kind, LinkConditions conditions, std::uint64_t seed)
        : kind_(kind), conditions_(conditions), rng_(coresdk_rng::RetreatRng::from_seed(seed)) {}

    // For messages sent from now on.
    void set_conditions(LinkConditions conditions) {
        conditions_ = conditions;
    }

    // While the link is down nothing arrives; what was sent is queued and arrives late once it is up again
    // (spike N: a real channel delivers its backlog after an outage, old state included).
    void set_down(std::uint64_t tick, bool down) {
        if (down_ && !down) {
            for (InFlight& message : in_flight_) {
                message.due = std::max(message.due, tick + conditions_.latency_ticks);
            }
        }
        down_ = down;
    }

    void send(std::uint64_t tick, T message) {
        std::uint64_t due = tick + conditions_.latency_ticks;
        // The draws happen in the Rust order (loss, then jitter only for a kept message), so a seeded harness
        // test drops the same messages.
        if (kind_ == LinkKind::Unreliable) {
            if (conditions_.loss > 0.0F && rng_.next_f32() < conditions_.loss) {
                return;
            }
        } else {
            // One round trip (at least a tick) per lost attempt.
            const std::uint64_t retry = (std::uint64_t{conditions_.latency_ticks} * 2U) + 1U;
            for (int attempt = 0;
                 attempt < max_attempts && conditions_.loss > 0.0F && rng_.next_f32() < conditions_.loss; ++attempt) {
                due += retry;
            }
        }
        if (conditions_.jitter_ticks > 0) {
            due += rng_.next_u64() % (std::uint64_t{conditions_.jitter_ticks} + 1U);
        }
        if (kind_ == LinkKind::Reliable) {
            // In order: nothing overtakes what was sent before.
            due = std::max(due, last_reliable_due_);
            last_reliable_due_ = due;
        }
        in_flight_.push_back(InFlight{.due = due, .sequence = next_sequence_++, .message = std::move(message)});
    }

    // Every message due at or before `tick`, in delivery order.
    [[nodiscard]] std::vector<T> deliver(std::uint64_t tick) {
        std::vector<T> out;
        if (down_) {
            return out;
        }
        std::ranges::stable_sort(in_flight_, [](const InFlight& a, const InFlight& b) {
            return a.due != b.due ? a.due < b.due : a.sequence < b.sequence;
        });
        std::size_t count = 0;
        while (count < in_flight_.size() && in_flight_[count].due <= tick) {
            out.push_back(std::move(in_flight_[count].message));
            ++count;
        }
        in_flight_.erase(in_flight_.begin(), in_flight_.begin() + static_cast<std::ptrdiff_t>(count));
        return out;
    }

    // Messages not delivered yet.
    [[nodiscard]] std::size_t waiting() const {
        return in_flight_.size();
    }

private:
    // A loss of 1 must not loop for ever; after this many the message goes through.
    static constexpr int max_attempts = 64;

    struct InFlight {
        std::uint64_t due = 0;
        std::uint64_t sequence = 0;
        T message;
    };

    LinkKind kind_;
    LinkConditions conditions_;
    coresdk_rng::RetreatRng rng_;
    std::vector<InFlight> in_flight_;
    std::uint64_t next_sequence_ = 0;
    std::uint64_t last_reliable_due_ = 0;
    bool down_ = false;
};

}  // namespace retreat::engine_net
