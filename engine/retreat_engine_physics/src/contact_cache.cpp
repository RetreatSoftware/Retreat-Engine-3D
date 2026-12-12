#include "retreat_engine_physics/contact_cache.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_engine_physics/narrow_phase.hpp"

namespace retreat::engine_physics {
namespace {

using coresdk_math::Vec3;

// The broad phase's order. Ranks change when bodies come and go, but two live bodies never swap, so the
// previous tick's contacts that are still live are already in this order under today's ranks.
struct OrderKey {
    std::uint32_t first_rank = 0;
    std::uint32_t second_kind = 0;
    std::uint32_t second_rank = 0;

    [[nodiscard]] auto operator<=>(const OrderKey&) const = default;
};

[[nodiscard]] OrderKey order_of(const BodyStore& store, BodyId first, BodyId second) {
    return {.first_rank = store.rank_of(first),
            .second_kind = second.is_static() ? 1U : 0U,
            .second_rank = store.rank_of(second)};
}

[[nodiscard]] Placed placed(const BodyStore& store, BodyId id) {
    if (id.is_static()) {
        const StaticBody& body = store.static_body(id);
        return {.shape = body.shape, .center = body.center, .rotation = body.rotation};
    }
    const MovingBody& body = store.moving(id);
    return {.shape = body.shape, .center = body.center, .rotation = body.rotation};
}

[[nodiscard]] Vec3 velocity(const BodyStore& store, BodyId id) {
    return id.is_static() ? Vec3{} : store.moving(id).linear;
}

[[nodiscard]] bool is_awake_mover(const BodyStore& store, BodyId id) {
    return !id.is_static() && !store.moving(id).asleep;
}

void carry_impulses(const Contact& old, CachedPoint& point) {
    for (int k = 0; k < old.count; ++k) {
        const CachedPoint& before = old.points[static_cast<std::size_t>(k)];
        if (before.point.feature == point.point.feature) {
            point.normal_impulse = before.normal_impulse;
            point.friction_impulse = before.friction_impulse;
        }
    }
}

// The contact of one pair, warm started from `old` (may be null). False when the pair is not close enough.
[[nodiscard]] bool make_contact(const BodyStore& store, const BodyPair& pair, const BroadPhaseSettings& settings,
                                const Contact* old, Contact& out) {
    const Vec3 relative = velocity(store, pair.first) - velocity(store, pair.second);
    const FaceMask internal =
        pair.second.is_static() ? store.static_body(pair.second).internal_faces : static_cast<FaceMask>(0);
    const CollideInput input{
        .margin = settings.contact_margin +
                  coresdk_math::min_of(length(relative) * settings.tick_seconds, settings.max_speed_margin),
        .previous_axis = old == nullptr ? no_axis : old->axis,
        .second_internal = internal};
    Manifold manifold;
    if (!collide(placed(store, pair.first), placed(store, pair.second), input, manifold)) {
        return false;
    }
    out = Contact{.first = pair.first,
                  .second = pair.second,
                  .normal = manifold.normal,
                  .points = {},
                  .count = manifold.count,
                  .axis = manifold.axis};
    for (int i = 0; i < manifold.count; ++i) {
        CachedPoint& cached = out.points[static_cast<std::size_t>(i)];
        cached.point = manifold.points[static_cast<std::size_t>(i)];
        if (old != nullptr) {
            carry_impulses(*old, cached);
        }
    }
    return true;
}

}  // namespace

void ContactCache::update(const BodyStore& store, std::span<const BodyPair> pairs, const BroadPhaseSettings& settings) {
    std::vector<Contact> old = std::move(contacts_);
    std::erase_if(old, [&store](const Contact& c) { return !store.is_live(c.first) || !store.is_live(c.second); });
    std::vector<Contact> next;
    next.reserve(old.size() + 8);

    // Two lists in the same order: one walk matches them.
    std::size_t at = 0;
    const auto keep_if_resting = [&](const Contact& contact) {
        if (!is_awake_mover(store, contact.first) && !is_awake_mover(store, contact.second)) {
            next.push_back(contact);
        }
    };
    for (const BodyPair& pair : pairs) {
        const OrderKey key = order_of(store, pair.first, pair.second);
        while (at < old.size() && order_of(store, old[at].first, old[at].second) < key) {
            keep_if_resting(old[at]);
            ++at;
        }
        const Contact* previous = nullptr;
        if (at < old.size() && old[at].first == pair.first && old[at].second == pair.second) {
            previous = &old[at];
            ++at;
        }
        Contact contact;
        if (make_contact(store, pair, settings, previous, contact)) {
            next.push_back(contact);
        }
    }
    for (; at < old.size(); ++at) {
        keep_if_resting(old[at]);
    }
    contacts_ = std::move(next);
}

void ContactCache::forget_body(BodyId body, std::vector<BodyId>& touched_moving) {
    for (const Contact& contact : contacts_) {
        if (contact.first == body && !contact.second.is_static()) {
            touched_moving.push_back(contact.second);
        } else if (contact.second == body) {
            touched_moving.push_back(contact.first);
        }
    }
    std::erase_if(contacts_, [body](const Contact& c) { return c.first == body || c.second == body; });
}

}  // namespace retreat::engine_physics
