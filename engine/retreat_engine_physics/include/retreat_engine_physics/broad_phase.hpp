// The broad phase: which pairs of bodies may touch this tick.
//
// Moving bodies: sort and sweep on x, rebuilt every call (stateless, so a snapshot needs nothing from it).
// Static bodies: looked up in the store's persistent grid, never swept. The result order is
// (rank of first, kind of second, rank of second), a total order made of keys only, so the narrow phase and
// the solver (P2, P3) see the same pairs in the same order on every machine, whatever order bodies were added.
#pragma once

#include <vector>

#include "retreat_engine_physics/body_store.hpp"
#include "retreat_engine_physics/tick.hpp"

namespace retreat::engine_physics {

struct BroadPhaseSettings {
    float contact_margin = 0.02F;   // every box is grown by this much
    float max_speed_margin = 4.0F;  // a moving awake body also grows by its speed * tick, at most this
    float tick_seconds = engine_physics::tick_seconds;
};

// `first` is always a moving body; in a moving-moving pair it has the smaller rank. A pair is reported when
// the grown bounds touch and at least one of the two is an awake moving body (a sleeper must be found by an
// awake body that reaches it, to wake it; two sleepers, or a sleeper and a static, are skipped).
struct BodyPair {
    BodyId first;
    BodyId second;
};

[[nodiscard]] std::vector<BodyPair> find_pairs(const BodyStore& store, const BroadPhaseSettings& settings);

}  // namespace retreat::engine_physics
