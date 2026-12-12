// "Show or play this once, however often the simulation replays it": the shared rule of one-shot sounds
// (retreat_engine_audio) and visual effects (task R6). Engine code, not contract. Rust: once_queue.rs.
//
// A request is remembered by id for effect_memory_ticks live ticks (longer than any rewind). It becomes due at once,
// or when the client's view of the past reaches the tick that asked for it.
#pragma once

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_api/effect_time.hpp"

namespace retreat::engine_core {

template <class T>
class OnceQueue {  // NOLINT(bugprone-exception-escape): MSVC's std::map allocates when moved
public:
    // Takes `request` unless its id was taken before. `tick` is the server tick being simulated.
    void add(const std::string& id, engine_api::EffectTime time, std::uint64_t tick, T request) {
        if (!seen_.try_emplace(id, live_ticks_).second) {
            return;
        }
        const std::uint64_t due = time == engine_api::EffectTime::Present ? 0 : tick;
        waiting_.emplace_back(due, std::move(request));
    }

    // The requests due at view tick `view` (empty: no view of the past, everything is due), in the order added.
    [[nodiscard]] std::vector<T> take_due(std::optional<double> view) {
        const double now = view.value_or(std::numeric_limits<double>::max());
        std::vector<T> due;
        std::vector<std::pair<std::uint64_t, T>> still_waiting;
        for (auto& [tick, request] : waiting_) {
            if (static_cast<double>(tick) <= now) {
                due.push_back(std::move(request));
            } else {
                still_waiting.emplace_back(tick, std::move(request));
            }
        }
        waiting_ = std::move(still_waiting);
        return due;
    }

    // One tick that is not a replay (catch-up ticks count): old ids are forgotten.
    void live_tick() {
        ++live_ticks_;
        std::erase_if(
            seen_, [this](const auto& entry) { return live_ticks_ - entry.second > engine_api::effect_memory_ticks; });
    }

private:
    // Id -> the live tick it came at.
    std::map<std::string, std::uint64_t> seen_;
    std::vector<std::pair<std::uint64_t, T>> waiting_;
    std::uint64_t live_ticks_ = 0;
};

}  // namespace retreat::engine_core
