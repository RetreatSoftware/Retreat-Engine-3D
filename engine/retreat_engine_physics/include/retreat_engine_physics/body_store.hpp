// Body storage with a stable solve key.
//
// Moving bodies live in slots (index + free list); static bodies are add-only and shared between copies of the
// store (a copy is a snapshot: the static list is copy-on-write, so copying never copies 1500 boxes).
// **Order never depends on slots or add order.** Every body has a unique `BodyKey` (its name); `rank_of`
// is the body's index among the live bodies of its kind sorted by key, a pure function of the live key set:
// two stores holding the same keys rank them the same whatever order they were built in, and a store that
// lacks some of the other's bodies still orders the shared ones the same way. Ranks are for comparing,
// never for identity (they change when a body is added or removed).
#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "retreat_engine_physics/body_id.hpp"
#include "retreat_engine_physics/body_key.hpp"
#include "retreat_engine_physics/contact.hpp"
#include "retreat_engine_physics/physics_error.hpp"
#include "retreat_engine_physics/shape.hpp"

namespace retreat::engine_physics {

class StaticSet;

// What a caller describes when adding a body. Kind `Fixed` makes a static body.
struct BodyDesc {
    BodyKey key;
    BodyKind kind = BodyKind::Dynamic;
    Shape shape;
    coresdk_math::Vec3 shape_offset;
    coresdk_math::Vec3 position;  // the entity's origin; the shape's center is position + rotated offset
    coresdk_math::Quat rotation;
    // Statics only: the map zone. Only boxes of one zone cover each other's faces (the seam filter), so
    // switching a zone off never leaves a face wrongly internal. 0 is the default zone.
    std::uint32_t zone = 0;
};

struct MovingBody {
    BodyKey key;
    BodyKind kind = BodyKind::Dynamic;
    Shape shape;
    coresdk_math::Vec3 shape_offset;
    coresdk_math::Vec3 center;  // the shape's center
    coresdk_math::Quat rotation;
    coresdk_math::Vec3 linear;
    bool asleep = false;
    bool alive = false;
};

struct StaticBody {
    BodyKey key;
    Shape shape;
    coresdk_math::Vec3 shape_offset;
    coresdk_math::Vec3 center;
    coresdk_math::Quat rotation;
    std::uint32_t zone = 0;
    FaceMask internal_faces = 0;  // faces covered by neighbouring statics, kept up to date by `add`
};

class BodyStore {
public:
    BodyStore();

    // Adds a body. Errors: EmptyKey, DuplicateKey (any live body, moving or static), InvalidShape, NonFinite.
    [[nodiscard]] std::expected<BodyId, PhysicsError> add(const BodyDesc& desc);
    // Removes a moving body; its slot is reused later. Errors: UnknownBody, StaticBody.
    [[nodiscard]] std::expected<void, PhysicsError> remove(BodyId id);

    [[nodiscard]] bool is_live(BodyId id) const;
    // Preconditions: is_live(id) and the matching kind (throws std::out_of_range otherwise).
    [[nodiscard]] const MovingBody& moving(BodyId id) const;
    [[nodiscard]] const StaticBody& static_body(BodyId id) const;
    // Every slot, dead ones included (check `alive`). For loops over moving bodies.
    [[nodiscard]] std::span<const MovingBody> moving_slots() const {
        return moving_;
    }
    // The id of the live body in `slot`. Precondition: moving_slots()[slot].alive.
    [[nodiscard]] BodyId moving_id(std::uint32_t slot) const {
        return BodyId::moving(slot, generations_[slot]);
    }
    [[nodiscard]] std::size_t live_moving_count() const {
        return sorted_.size();
    }
    [[nodiscard]] std::size_t static_count() const;
    [[nodiscard]] std::optional<BodyId> find(const BodyKey& key) const;

    // Position in the key order among the live bodies of the same kind (moving or static): 0 is the smallest key.
    [[nodiscard]] std::uint32_t rank_of(BodyId id) const;

    // Updates; errors: UnknownBody, StaticBody, NonFinite (the body is unchanged). Writing a position or velocity
    // wakes the body: a sleeper would otherwise keep the contacts of the place where it fell asleep.
    [[nodiscard]] std::expected<void, PhysicsError> set_center(BodyId id, coresdk_math::Vec3 center);
    [[nodiscard]] std::expected<void, PhysicsError> set_linear_velocity(BodyId id, coresdk_math::Vec3 linear);
    [[nodiscard]] std::expected<void, PhysicsError> set_asleep(BodyId id, bool asleep);

    // Appends to `out` every static body whose bounds touch `box`, sorted by rank (never by grid or add order).
    void statics_overlapping(const Aabb& box, std::vector<BodyId>& out) const;

private:
    [[nodiscard]] std::size_t position_of(const BodyKey& key) const;  // lower bound in sorted_
    void renumber_from(std::size_t position);

    std::vector<MovingBody> moving_;
    std::vector<std::uint32_t> free_;         // dead slots, reused last in first out
    std::vector<std::uint32_t> sorted_;       // live slots by key
    std::vector<std::uint32_t> ranks_;        // per slot: its position in sorted_ (valid while alive)
    std::vector<std::uint32_t> generations_;  // per slot: how often it has been freed
    std::shared_ptr<StaticSet> statics_;
};

}  // namespace retreat::engine_physics
