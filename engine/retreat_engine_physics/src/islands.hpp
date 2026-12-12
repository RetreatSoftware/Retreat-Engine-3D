// Sleeping (private to the library). An island is a set of moving bodies joined by contacts; it sleeps and
// wakes as a whole. Static bodies never join two bodies.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "retreat_engine_physics/body_store.hpp"
#include "retreat_engine_physics/contact_cache.hpp"

namespace retreat::engine_physics {

inline constexpr float sleep_linear_speed = 0.05F;  // m/s
inline constexpr float sleep_angular_speed = 0.1F;  // rad/s
inline constexpr float sleep_after_seconds = 0.5F;

// Per slot: the slot of its island's root, the member with the lowest rank.
[[nodiscard]] std::vector<std::uint32_t> island_roots(const BodyStore& store, std::span<const Contact> contacts);

// Wakes every sleeper that shares an island with an awake body.
void wake_islands(BodyStore& store, std::span<const std::uint32_t> roots);

// Advances the still time of awake bodies and puts whole islands to sleep. Only dynamic bodies sleep, so a
// character keeps its island awake. Returns how many moving bodies stay awake.
[[nodiscard]] std::uint32_t update_sleep(BodyStore& store, std::span<const std::uint32_t> roots);

}  // namespace retreat::engine_physics
