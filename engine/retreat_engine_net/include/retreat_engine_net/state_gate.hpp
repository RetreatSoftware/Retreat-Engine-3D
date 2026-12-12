// The stale-state rule (spike N): the unreliable channel may deliver old messages late, even seconds after an
// outage, so the receiver drops state not newer than the newest it has applied, by tick. The state assembler
// (task N3) gathers the chunks of one tick and calls `applied` once the tick is complete.
#pragma once

#include <cstdint>
#include <optional>

namespace retreat::engine_net {

class NewestTickGate {
public:
    // True when state of `tick` must be dropped.
    [[nodiscard]] bool is_stale(std::uint64_t tick) const {
        return newest_.has_value() && tick <= *newest_;
    }
    void applied(std::uint64_t tick) {
        if (!is_stale(tick)) {
            newest_ = tick;
        }
    }
    [[nodiscard]] std::optional<std::uint64_t> newest() const {
        return newest_;
    }

private:
    std::optional<std::uint64_t> newest_;
};

}  // namespace retreat::engine_net
