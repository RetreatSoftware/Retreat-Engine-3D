// The handle of one thing in the world. Opaque: modules never see EnTT's types.
//
// Contract: an Entity is valid on one machine for one run. Its bits depend on history (EnTT recycles
// indices and bumps a version), so they are NEVER sent over the wire, hashed, saved, compared with `<` or
// used to decide an order a simulation depends on. Name an entity (name.hpp) and order by name instead.
#pragma once

#include <cstdint>

namespace retreat::engine_api {

struct Entity {
    static constexpr std::uint32_t null_bits = 0xFFFFFFFFU;

    std::uint32_t bits = null_bits;

    [[nodiscard]] constexpr bool is_null() const {
        return bits == null_bits;
    }
    [[nodiscard]] constexpr bool operator==(const Entity&) const = default;
};

}  // namespace retreat::engine_api
