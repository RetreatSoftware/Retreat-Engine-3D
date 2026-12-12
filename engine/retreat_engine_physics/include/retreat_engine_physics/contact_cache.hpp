// The contacts of the world, kept from tick to tick for warm starting and box-box hysteresis.
//
// A plain value (copying it is a snapshot; it belongs beside the BodyStore it was built from). Contacts are in
// the broad phase's order, (rank of first, kind of second, rank of second), never slot order. A contact is
// matched to a pair by the two BodyIds, whose generation makes a reused slot a different body.
//
// The solver (P3) reads `contacts_for_solver` and writes the impulses back; this class only carries them over
// to the points with the same feature id.
#pragma once

#include <array>
#include <span>
#include <vector>

#include "retreat_engine_physics/body_store.hpp"
#include "retreat_engine_physics/broad_phase.hpp"
#include "retreat_engine_physics/contact.hpp"

namespace retreat::engine_physics {

struct CachedPoint {
    ContactPoint point;
    float normal_impulse = 0.0F;
    coresdk_math::Vec3 friction_impulse;  // a world vector, so it survives a change of tangent basis
};

struct Contact {
    BodyId first;               // always a moving body; of two moving bodies, the lower rank
    BodyId second;              // moving or static
    coresdk_math::Vec3 normal;  // from first to second
    std::array<CachedPoint, max_contact_points> points{};
    int count = 0;
    std::uint8_t axis = no_axis;
};

class ContactCache {
public:
    // Replaces the contacts with those of `pairs` (the result of `find_pairs` on `store`). A pair's contact is
    // reported up to the speculative margin: contact_margin + min(|relative velocity| * tick, max_speed_margin).
    // Contacts with no awake moving body are kept as they were (the broad phase skips such pairs, and they are
    // what lets a woken pile wake as a whole). Contacts of removed bodies are dropped.
    void update(const BodyStore& store, std::span<const BodyPair> pairs, const BroadPhaseSettings& settings);

    // Drops every contact of `body` (call when removing or teleporting it) and appends the other moving bodies
    // it touched, which the caller wakes.
    void forget_body(BodyId body, std::vector<BodyId>& touched_moving);

    // In solve order. Both spans point into this cache and are valid until its next update or forget_body.
    [[nodiscard]] std::span<const Contact> contacts() const {
        return contacts_;
    }
    [[nodiscard]] std::span<Contact> contacts_for_solver() {
        return contacts_;
    }

private:
    std::vector<Contact> contacts_;
};

}  // namespace retreat::engine_physics
