// The two hashes of a world. Both walk bodies in key order and never include a slot, id or free list, so
// worlds with the same bodies hash alike whatever order they were built in.
#include <cstdint>
#include <vector>

#include "retreat_engine_physics/world.hpp"

namespace retreat::engine_physics {
namespace {

void hash_shape(Fnv1a64& hash, const Shape& shape) {
    hash.byte(static_cast<std::uint8_t>(shape.type));
    hash.vec(shape.half);
    hash.real(shape.radius);
    hash.real(shape.half_height);
}

void hash_body(Fnv1a64& hash, const BodyStore& store, BodyId id) {
    if (id.is_static()) {
        const StaticBody& body = store.static_body(id);
        hash.text(body.key.text());
        hash.byte(static_cast<std::uint8_t>(BodyKind::Fixed));
        hash_shape(hash, body.shape);
        hash.vec(body.shape_offset);
        hash.vec(body.position);
        hash.quat(body.rotation);
        hash.word(body.zone);
        hash.real(body.friction);
        hash.real(body.restitution);
    } else {
        const MovingBody& body = store.moving(id);
        hash.text(body.key.text());
        hash.byte(static_cast<std::uint8_t>(body.kind));
        hash_shape(hash, body.shape);
        hash.vec(body.shape_offset);
        hash.vec(body.position);
        hash.quat(body.rotation);
        hash.vec(body.linear);
        hash.vec(body.angular);
        hash.real(body.sleep_time);
        hash.byte(body.asleep ? 1 : 0);
        hash.real(body.friction);
        hash.real(body.restitution);
    }
    // Static flags; 1 is intangible for a moving body too.
    hash.byte(id.is_static() ? store.static_flags(id) : static_cast<std::uint8_t>(store.is_intangible(id) ? 1 : 0));
}

[[nodiscard]] const BodyKey& key_of(const BodyStore& store, BodyId id) {
    return id.is_static() ? store.static_body(id).key : store.moving(id).key;
}

}  // namespace

void World::hash_state(Fnv1a64& hash) const {
    std::vector<BodyId> ids;
    bodies_.ids_in_key_order(ids);
    for (const BodyId id : ids) {
        // A removed body no longer exists for the hash, whatever tick each machine forgets it.
        if ((bodies_.static_flags(id) & static_state::retired) != 0) {
            continue;
        }
        hash.text(key_of(bodies_, id).text());
        if (id.is_static()) {
            hash.vec(bodies_.static_body(id).position);
            hash.quat(bodies_.static_body(id).rotation);
        } else {
            hash.vec(bodies_.moving(id).position);
            hash.quat(bodies_.moving(id).rotation);
        }
    }
}

std::uint64_t World::state_hash() const {
    Fnv1a64 hash;
    hash_state(hash);
    return hash.value();
}

std::uint64_t World::full_hash() const {
    Fnv1a64 hash;
    std::vector<BodyId> ids;
    bodies_.ids_in_key_order(ids);
    hash.word(static_cast<std::uint32_t>(ids.size()));
    for (const BodyId id : ids) {
        hash_body(hash, bodies_, id);
    }
    for (const Contact& contact : contacts_.contacts()) {
        hash.text(key_of(bodies_, contact.first).text());
        hash.text(key_of(bodies_, contact.second).text());
        hash.byte(contact.axis);
        hash.vec(contact.normal);
        hash.word(static_cast<std::uint32_t>(contact.count));
        for (int i = 0; i < contact.count; ++i) {
            const CachedPoint& point = contact.points[static_cast<std::size_t>(i)];
            hash.word(point.point.feature);
            hash.vec(point.point.position);
            hash.real(point.point.separation);
            hash.real(point.normal_impulse);
            hash.vec(point.friction_impulse);
        }
    }
    return hash.value();
}

}  // namespace retreat::engine_physics
