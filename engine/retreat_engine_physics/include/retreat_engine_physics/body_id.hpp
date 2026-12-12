// A handle to a body slot. It is only a lookup: it follows add order and slot reuse, so it has NO ordering
// operators on purpose. Order bodies by `BodyStore::rank_of`, which derives from the body keys.
// A moving id also carries its slot's generation, so an id kept past `remove` never matches the body that
// reuses the slot (equality only: the generation never orders or hashes anything).
#pragma once

#include <cstdint>

namespace retreat::engine_physics {

class BodyId {
public:
    BodyId() = default;

    [[nodiscard]] static BodyId moving(std::uint32_t index, std::uint32_t generation = 0) {
        return {index, false, generation};
    }
    // Statics are never removed, so their generation is always 0.
    [[nodiscard]] static BodyId fixed(std::uint32_t index) {
        return {index, true, 0};
    }

    [[nodiscard]] bool is_static() const {
        return is_static_;
    }
    // The slot in the moving-body list or in the static list.
    [[nodiscard]] std::uint32_t index() const {
        return index_;
    }
    [[nodiscard]] std::uint32_t generation() const {
        return generation_;
    }
    [[nodiscard]] bool operator==(const BodyId&) const = default;

private:
    BodyId(std::uint32_t index, bool is_static_body, std::uint32_t generation)
        : index_(index), generation_(generation), is_static_(is_static_body) {}

    std::uint32_t index_ = 0;
    std::uint32_t generation_ = 0;
    bool is_static_ = false;
};

}  // namespace retreat::engine_physics
