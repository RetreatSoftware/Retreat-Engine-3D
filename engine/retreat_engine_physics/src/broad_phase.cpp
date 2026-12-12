#include "retreat_engine_physics/broad_phase.hpp"

#include <algorithm>
#include <cstdint>

#include "retreat_coresdk_math/scalar.hpp"

namespace retreat::engine_physics {
namespace {

struct Entry {
    Aabb box;
    BodyId id;
    std::uint32_t rank = 0;
    bool awake = false;
};

// A pair with its sort key: (rank of first, 0 for moving or 1 for static second, rank of second).
struct KeyedPair {
    std::uint32_t first_rank = 0;
    std::uint32_t second_kind = 0;
    std::uint32_t second_rank = 0;
    BodyPair pair;
};

}  // namespace

std::vector<BodyPair> find_pairs(const BodyStore& store, const BroadPhaseSettings& settings) {
    std::vector<Entry> entries;
    entries.reserve(store.live_moving_count());
    const auto slots = store.moving_slots();
    for (std::uint32_t slot = 0; slot < slots.size(); ++slot) {
        const MovingBody& body = slots[slot];
        if (!body.alive) {
            continue;
        }
        const float grow =
            settings.contact_margin + (body.asleep ? 0.0F
                                                   : coresdk_math::min_of(length(body.linear) * settings.tick_seconds,
                                                                          settings.max_speed_margin));
        const BodyId id = store.moving_id(slot);
        entries.push_back({.box = grown(bounds_of(body.shape, body.center(), body.rotation), grow),
                           .id = id,
                           .rank = store.rank_of(id),
                           .awake = !body.asleep});
    }
    // Sort by (low x, rank): ranks are unique, so this is a total order and the sweep is the same
    // whatever the slot order was. Every moving body is swept, sleepers too, so an awake body finds them.
    std::ranges::sort(entries, [](const Entry& left, const Entry& right) {
        if (left.box.low.x != right.box.low.x) {
            return left.box.low.x < right.box.low.x;
        }
        return left.rank < right.rank;
    });

    std::vector<KeyedPair> keyed;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const Entry& first = entries[i];
        for (std::size_t j = i + 1; j < entries.size() && entries[j].box.low.x <= first.box.high.x; ++j) {
            const Entry& second = entries[j];
            if (!(first.awake || second.awake) || !overlaps(first.box, second.box) ||
                !store.meets(first.id, second.id)) {
                continue;
            }
            const Entry& lower = first.rank < second.rank ? first : second;
            const Entry& upper = first.rank < second.rank ? second : first;
            keyed.push_back({.first_rank = lower.rank,
                             .second_kind = 0,
                             .second_rank = upper.rank,
                             .pair = {.first = lower.id, .second = upper.id}});
        }
    }
    std::vector<BodyId> found;
    for (const Entry& entry : entries) {
        if (!entry.awake) {
            continue;
        }
        found.clear();
        store.statics_overlapping(entry.box, found);
        for (const BodyId other : found) {
            if (!store.meets(entry.id, other)) {
                continue;
            }
            keyed.push_back({.first_rank = entry.rank,
                             .second_kind = 1,
                             .second_rank = store.rank_of(other),
                             .pair = {.first = entry.id, .second = other}});
        }
    }
    // The solve order. All three numbers come from keys, and no two pairs share all three.
    std::ranges::sort(keyed, [](const KeyedPair& left, const KeyedPair& right) {
        if (left.first_rank != right.first_rank) {
            return left.first_rank < right.first_rank;
        }
        if (left.second_kind != right.second_kind) {
            return left.second_kind < right.second_kind;
        }
        return left.second_rank < right.second_rank;
    });
    std::vector<BodyPair> pairs;
    pairs.reserve(keyed.size());
    for (const KeyedPair& entry : keyed) {
        pairs.push_back(entry.pair);
    }
    return pairs;
}

}  // namespace retreat::engine_physics
