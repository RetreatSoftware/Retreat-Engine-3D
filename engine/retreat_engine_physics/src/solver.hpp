// The contact solver (private to the library): sequential impulses with soft contacts and substeps, the
// "soft step" of Box2D v3 (TGS Soft), with its restitution pass.
//
// Constraints are built and solved in the order of the contact list (keys, never slots). Gravity, integration
// and limits are per body, so their loops may walk slots. No sum over bodies ever feeds back into state.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "retreat_engine_physics/body_store.hpp"
#include "retreat_engine_physics/contact_cache.hpp"

namespace retreat::engine_physics {

inline constexpr int solver_substeps = 4;
inline constexpr float contact_hertz = 30.0F;
inline constexpr float contact_damping_ratio = 10.0F;
inline constexpr float max_push_speed = 3.0F;               // m/s, how fast overlap is pushed out
inline constexpr float restitution_speed_threshold = 1.0F;  // m/s, slower impacts do not bounce
// Safety limits. The linear one is what the broad phase's speed margin covers in one tick.
inline constexpr float max_linear_speed = 256.0F;   // m/s
inline constexpr float max_angular_speed = 100.0F;  // rad/s

struct SolveResult {
    std::uint32_t constraints = 0;
    std::vector<std::uint32_t> not_finite;  // slots of the islands that were put back, in slot order
};

// Advances every awake moving body by one tick and stores the impulses in `contacts`. `roots` is
// `island_roots` of the same contacts. An island with a non-finite value keeps its poses, with no velocity
// and no impulses, and its slots are reported.
[[nodiscard]] SolveResult solve(BodyStore& store, std::span<Contact> contacts, std::span<const std::uint32_t> roots);

}  // namespace retreat::engine_physics
