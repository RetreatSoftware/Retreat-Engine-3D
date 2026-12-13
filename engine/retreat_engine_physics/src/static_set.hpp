// The static bodies of a BodyStore and their persistent grid (private to the library).
//
// Static bodies never move, so the grid is built once, as bodies are added: columns of `cell_size` metres on
// x and z (height is left to the exact test; maps are wide and flat). A query touches the columns its box
// covers instead of every static body (the mines have about 1500). A static body covering more than
// `max_cells_per_axis` columns on an axis goes into a short "large" list that every query tests, and a query
// box covering more than that scans every static body: both keep the cell loop small and the cell count from
// overflowing. Results are sorted by key rank, never by cell or add order.
#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

#include "retreat_engine_physics/body_key.hpp"
#include "retreat_engine_physics/body_store.hpp"

namespace retreat::engine_physics {

class StaticSet {
public:
    static constexpr float cell_size = 8.0F;
    static constexpr std::int64_t max_cells_per_axis = 256;

    [[nodiscard]] std::size_t size() const {
        return bodies_.size();
    }
    [[nodiscard]] bool contains(const BodyKey& key) const;
    [[nodiscard]] const StaticBody& at(std::uint32_t index) const {
        return bodies_.at(index);
    }
    [[nodiscard]] std::uint32_t rank(std::uint32_t index) const {
        return ranks_.at(index);
    }
    // The index of the static body with this key, if any.
    [[nodiscard]] bool find(const BodyKey& key, std::uint32_t& index) const;

    // Adds a validated body and returns its index. The caller has checked the key is not in use.
    std::uint32_t add(StaticBody body);

    [[nodiscard]] std::span<const std::uint32_t> in_key_order() const {
        return sorted_;
    }
    // Forgets a body: it leaves the key order and every query, and its key can be used again. Its index stays
    // taken, so ids of other bodies do not move.
    void release(std::uint32_t index);
    [[nodiscard]] bool is_released(std::uint32_t index) const {
        return released_.at(index) != 0;
    }
    // The internal faces of body `index` when the bodies listed in `absent` (ascending) cover nothing.
    [[nodiscard]] FaceMask internal_faces(std::uint32_t index, std::span<const std::uint32_t> absent) const;

    // Indices of the bodies whose bounds touch `box`, sorted by rank.
    void overlapping(const Aabb& box, std::vector<std::uint32_t>& out) const;

private:
    using Cell = std::pair<std::int32_t, std::int32_t>;

    [[nodiscard]] std::size_t position_of(const BodyKey& key) const;
    void update_internal_faces(std::uint32_t added);
    void renumber_from(std::size_t position);

    std::vector<StaticBody> bodies_;
    std::vector<Aabb> bounds_;
    std::vector<std::uint32_t> sorted_;   // indices by key
    std::vector<std::uint32_t> ranks_;    // per index: position in sorted_
    std::vector<std::uint8_t> released_;  // per index: 1 when forgotten
    // Lookup only: results are sorted afterwards, so the map's iteration order never matters.
    std::map<Cell, std::vector<std::uint32_t>> cells_;
    std::vector<std::uint32_t> large_;
    // Per index: the bodies near enough to cover one of its faces, by rank when last computed (the order
    // does not matter: a mask depends only on the set).
    std::vector<std::vector<std::uint32_t>> neighbours_;
};

}  // namespace retreat::engine_physics
