// Generational slots behind a handle type. A destroyed slot is reused only after `release` handed it to the backend.
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace retreat::engine_gpu {

template <typename Id, typename Info>
class SlotTable {
public:
    [[nodiscard]] Id insert(Info info) {
        std::uint32_t index = 0;
        if (free_.empty()) {
            index = static_cast<std::uint32_t>(slots_.size());
            slots_.emplace_back();
        } else {
            index = free_.back();
            free_.pop_back();
        }
        Slot& slot = slots_[index];
        slot.info = std::move(info);
        ++live_;
        return Id{.index = index, .generation = slot.generation};
    }

    [[nodiscard]] Info* find(Id id) {
        if (id.index >= slots_.size() || slots_[id.index].generation != id.generation) {
            return nullptr;
        }
        auto& info = slots_[id.index].info;
        return info ? &*info : nullptr;
    }

    /// `id` must be live.
    void destroy(Id id) {
        Slot& slot = slots_[id.index];
        slot.info.reset();
        ++slot.generation;
        --live_;
        pending_.push_back(id.index);
    }

    /// Calls `free_object(slot)` for every destroyed slot and makes it reusable.
    template <typename Free>
    void release(const Free& free_object) {
        for (const std::uint32_t index : pending_) {
            free_object(index);
            free_.push_back(index);
        }
        pending_.clear();
    }

    [[nodiscard]] std::vector<Id> live_ids() const {
        std::vector<Id> ids;
        for (std::uint32_t index = 0; index < slots_.size(); ++index) {
            if (slots_[index].info) {
                ids.push_back(Id{.index = index, .generation = slots_[index].generation});
            }
        }
        return ids;
    }

    [[nodiscard]] std::uint32_t live_count() const {
        return live_;
    }
    [[nodiscard]] std::uint32_t pending_count() const {
        return static_cast<std::uint32_t>(pending_.size());
    }

private:
    struct Slot {
        std::optional<Info> info{};
        std::uint32_t generation = 1;  // 0 is the null handle
    };
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_;
    std::vector<std::uint32_t> pending_;
    std::uint32_t live_ = 0;
};

}  // namespace retreat::engine_gpu
