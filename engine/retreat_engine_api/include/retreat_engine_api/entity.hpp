// The handle of one thing in the world. Opaque: modules never see EnTT's types.
//
// Contract: an Entity is valid on one machine for one run, but EnTT keeps only 12 version bits and reuses the
// newest freed index first: a slot spawned and despawned every tick wraps its version in about 64 s and an old
// handle then looks alive. So never keep an Entity as the identity of something long-lived (history, pending
// work, messages): keep its name and look it up again. Its bits depend on history (EnTT recycles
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
