// Body storage with a stable solve key.
//
// Moving bodies live in slots (index + free list); static bodies are add-only and shared between copies of the
// store (a copy is a snapshot: the static list is copy-on-write, so copying never copies 1500 boxes). What
// changes about a static at run time (intangible, disabled, retired: `static_state`) is a small list of its
// own, so switching a door or a map zone never copies the static list.
// **Order never depends on slots or add order.** Every body has a unique `BodyKey` (its name); `rank_of`
// is the body's index among the live bodies of its kind sorted by key, a pure function of the live key set:
// two stores holding the same keys rank them the same whatever order they were built in, and a store that
// lacks some of the other's bodies still orders the shared ones the same way. Ranks are for comparing,
// never for identity (they change when a body is added or removed).
//
// A body's pose is its origin (the entity's Transform) and rotation; the shape's center is derived from them,
// so a pose written here (teleport, wire snapping) is read back with the same bits.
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
#include "retreat_engine_physics/mass.hpp"
#include "retreat_engine_physics/physics_error.hpp"
#include "retreat_engine_physics/shape.hpp"

namespace retreat::engine_physics {

class StaticSet;

// Why a static body is not solid, as bit flags. 0 is a solid body.
namespace static_state {
inline constexpr std::uint8_t intangible = 1;  // `physics.set_intangible`
inline constexpr std::uint8_t disabled = 2;    // its map zone is not active
inline constexpr std::uint8_t retired = 4;     // removed, kept until no rewind can bring it back
}  // namespace static_state

// Rapier's default friction, which the Rust build never changed. A contact with a character has none.
inline constexpr float default_friction = 0.5F;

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
    float friction = default_friction;  // a contact uses the average of its two bodies
    float restitution = 0.0F;           // bounciness, 0 to 1; a contact uses the average of its two bodies
};

struct MovingBody {
    BodyKey key;
    BodyKind kind = BodyKind::Dynamic;
    Shape shape;
    coresdk_math::Vec3 shape_offset;
    coresdk_math::Vec3 position;  // the entity's origin
    coresdk_math::Quat rotation;
    coresdk_math::Vec3 linear;
    coresdk_math::Vec3 angular;  // always zero for a character
    MassProperties mass;
    float friction = default_friction;
    float restitution = 0.0F;
    float sleep_time = 0.0F;  // seconds spent slow enough to fall asleep
    bool asleep = false;
    bool intangible = false;
    bool alive = false;

    // The shape's center, which is also the center of mass.
    [[nodiscard]] coresdk_math::Vec3 center() const {
        return position + rotate(rotation, shape_offset);
    }
};

struct StaticBody {
    BodyKey key;
    Shape shape;
    coresdk_math::Vec3 shape_offset;
    coresdk_math::Vec3 position;  // the entity's origin
    coresdk_math::Vec3 center;    // the shape's center
    coresdk_math::Quat rotation;
    std::uint32_t zone = 0;
    FaceMask internal_faces = 0;  // faces covered by neighbouring statics; use BodyStore::internal_faces
    float friction = default_friction;
    float restitution = 0.0F;
};

// The part of a moving body that a step or a server state changes.
struct Motion {
    coresdk_math::Vec3 position;
    coresdk_math::Quat rotation;
    coresdk_math::Vec3 linear;
    coresdk_math::Vec3 angular;
    float sleep_time = 0.0F;
    bool asleep = false;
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
    // Every live body, moving and static, in key order (hashes and replication walk this).
    void ids_in_key_order(std::vector<BodyId>& out) const;

    // Position in the key order among the live bodies of the same kind (moving or static): 0 is the smallest key.
    [[nodiscard]] std::uint32_t rank_of(BodyId id) const;

    // Updates; errors: UnknownBody, StaticBody, NonFinite (the body is unchanged). Writing a position or velocity
    // wakes the body: a sleeper would otherwise keep the contacts of the place where it fell asleep.
    // RotationLocked: a character's angular velocity cannot be set.
    [[nodiscard]] std::expected<void, PhysicsError> set_position(BodyId id, coresdk_math::Vec3 position);
    [[nodiscard]] std::expected<void, PhysicsError> set_linear_velocity(BodyId id, coresdk_math::Vec3 linear);
    [[nodiscard]] std::expected<void, PhysicsError> set_angular_velocity(BodyId id, coresdk_math::Vec3 angular);
    [[nodiscard]] std::expected<void, PhysicsError> set_asleep(BodyId id, bool asleep);
    // Replaces the whole motion **without** waking: the solver's write-back and wire snapping.
    [[nodiscard]] std::expected<void, PhysicsError> write_motion(BodyId id, const Motion& motion);
    // The one way a body wakes: clears the flag and the time it was still. A static or dead id is ignored.
    void wake(BodyId id);

    // An intangible body (moving or static) meets only static bodies that are not intangible.
    [[nodiscard]] std::expected<void, PhysicsError> set_intangible(BodyId id, bool intangible);
    [[nodiscard]] bool is_intangible(BodyId id) const;
    // Statics only. A disabled (map zone) or retired (removed) body touches nothing and casts miss it.
    // Errors: UnknownBody, MovingBody.
    [[nodiscard]] std::expected<void, PhysicsError> set_disabled(BodyId id, bool disabled);
    [[nodiscard]] std::expected<void, PhysicsError> retire(BodyId id);  // one way; a copy of the store restores
    // Forgets a retired static for good, so its key can be used again. Errors: UnknownBody, MovingBody,
    // NotRetired.
    [[nodiscard]] std::expected<void, PhysicsError> release(BodyId id);
    // The `static_state` flags of a static body; 0 for a moving one.
    [[nodiscard]] std::uint8_t static_flags(BodyId id) const;
    // Whether two live bodies can touch at all: the one collision filter (broad phase, casts).
    [[nodiscard]] bool meets(BodyId a, BodyId b) const;
    // The internal faces of a static box that count now: a face covered with help from an intangible box does not.
    [[nodiscard]] FaceMask internal_faces(BodyId id) const;

    // Appends to `out` every static body whose bounds touch `box`, sorted by rank (never by grid or add order).
    void statics_overlapping(const Aabb& box, std::vector<BodyId>& out) const;

private:
    [[nodiscard]] std::size_t position_of(const BodyKey& key) const;  // lower bound in sorted_
    void renumber_from(std::size_t position);
    [[nodiscard]] std::expected<void, PhysicsError> check_moving(BodyId id) const;
    [[nodiscard]] std::expected<void, PhysicsError> check_static(BodyId id) const;
    void write_static_flag(std::uint32_t index, std::uint8_t flag, bool set);

    std::vector<MovingBody> moving_;
    std::vector<std::uint32_t> free_;             // dead slots, reused last in first out
    std::vector<std::uint32_t> sorted_;           // live slots by key
    std::vector<std::uint32_t> ranks_;            // per slot: its position in sorted_ (valid while alive)
    std::vector<std::uint32_t> generations_;      // per slot: how often it has been freed
    std::vector<std::uint32_t> flagged_statics_;  // static indices with any `static_state` flag, ascending
    std::vector<std::uint8_t> flags_;             // parallel to flagged_statics_
    std::shared_ptr<StaticSet> statics_;
};

}  // namespace retreat::engine_physics
