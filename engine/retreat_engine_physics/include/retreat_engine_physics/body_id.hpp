// A handle to a body slot. It is only a lookup: it follows add order and slot reuse, so it has NO ordering
// operators on purpose. Order bodies by `BodyStore::rank_of`, which derives from the body keys.
#pragma once

#include <cstdint>

namespace retreat::engine_physics {

class BodyId {
public:
    BodyId() = default;

    [[nodiscard]] static BodyId moving(std::uint32_t index) {
        return BodyId(index, false);
    }
    [[nodiscard]] static BodyId fixed(std::uint32_t index) {
        return BodyId(index, true);
    }

    [[nodiscard]] bool is_static() const {
        return is_static_;
    }
    // The slot in the moving-body list or in the static list.
    [[nodiscard]] std::uint32_t index() const {
        return index_;
    }
    [[nodiscard]] bool operator==(const BodyId&) const = default;

private:
    BodyId(std::uint32_t index, bool is_static_body) : index_(index), is_static_(is_static_body) {}

    std::uint32_t index_ = 0;
    bool is_static_ = false;
};

}  // namespace retreat::engine_physics
