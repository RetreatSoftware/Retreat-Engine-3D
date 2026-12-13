#include "static_set.hpp"

#include <algorithm>

#include "internal_faces.hpp"
#include "retreat_coresdk_math/scalar.hpp"

namespace retreat::engine_physics {
namespace {

// 64 bits, so a loop over a range that ends at the highest cell still ends.
struct CellRange {
    std::int64_t low_x = 0;
    std::int64_t high_x = 0;
    std::int64_t low_z = 0;
    std::int64_t high_z = 0;

    [[nodiscard]] std::int64_t span_x() const {
        return high_x - low_x + 1;
    }
    [[nodiscard]] std::int64_t span_z() const {
        return high_z - low_z + 1;
    }
};

// Division by 8 is exact, and to_i32_floor clamps, so a huge coordinate gives a huge (never undefined) cell.
CellRange cells_of(const Aabb& box) {
    constexpr float scale = 1.0F / StaticSet::cell_size;
    return {.low_x = coresdk_math::to_i32_floor(box.low.x * scale),
            .high_x = coresdk_math::to_i32_floor(box.high.x * scale),
            .low_z = coresdk_math::to_i32_floor(box.low.z * scale),
            .high_z = coresdk_math::to_i32_floor(box.high.z * scale)};
}

bool too_wide(const CellRange& range) {
    return range.span_x() > StaticSet::max_cells_per_axis || range.span_z() > StaticSet::max_cells_per_axis;
}

}  // namespace

std::size_t StaticSet::position_of(const BodyKey& key) const {
    const auto found = std::ranges::lower_bound(
        sorted_, key, {}, [this](std::uint32_t index) -> const BodyKey& { return bodies_[index].key; });
    return static_cast<std::size_t>(found - sorted_.begin());
}

bool StaticSet::contains(const BodyKey& key) const {
    std::uint32_t index = 0;
    return find(key, index);
}

bool StaticSet::find(const BodyKey& key, std::uint32_t& index) const {
    const std::size_t position = position_of(key);
    if (position < sorted_.size() && bodies_[sorted_[position]].key == key) {
        index = sorted_[position];
        return true;
    }
    return false;
}

std::uint32_t StaticSet::add(StaticBody body) {
    const auto index = static_cast<std::uint32_t>(bodies_.size());
    const Aabb box = bounds_of(body.shape, body.center, body.rotation);
    const std::size_t position = position_of(body.key);
    bodies_.push_back(std::move(body));
    bounds_.push_back(box);
    neighbours_.emplace_back();
    ranks_.push_back(0);
    sorted_.insert(sorted_.begin() + static_cast<std::ptrdiff_t>(position), index);
    released_.push_back(0);
    renumber_from(position);
    const CellRange range = cells_of(box);
    if (too_wide(range)) {
        large_.push_back(index);
    } else {
        for (std::int64_t x = range.low_x; x <= range.high_x; ++x) {
            for (std::int64_t z = range.low_z; z <= range.high_z; ++z) {
                cells_[{static_cast<std::int32_t>(x), static_cast<std::int32_t>(z)}].push_back(index);
            }
        }
    }
    update_internal_faces(index);
    return index;
}

// The new box can cover faces of its neighbours and they can cover its own: recompute all of them. A mask is a
// function of the boxes present, so the add order does not matter.
void StaticSet::update_internal_faces(std::uint32_t added) {
    std::vector<std::uint32_t> touched;
    overlapping(grown(bounds_[added], seam_tolerance), touched);
    std::vector<std::uint32_t> around;
    std::vector<const StaticBody*> neighbours;
    for (const std::uint32_t index : touched) {
        around.clear();
        overlapping(grown(bounds_[index], seam_tolerance), around);
        neighbours.clear();
        for (const std::uint32_t other : around) {
            neighbours.push_back(&bodies_[other]);
        }
        neighbours_[index] = around;
        bodies_[index].internal_faces = internal_faces_of(bodies_[index], neighbours);
    }
}

void StaticSet::renumber_from(std::size_t position) {
    for (std::size_t i = position; i < sorted_.size(); ++i) {
        ranks_[sorted_[i]] = static_cast<std::uint32_t>(i);
    }
}

void StaticSet::release(std::uint32_t index) {
    if (is_released(index)) {
        return;
    }
    const std::size_t position = position_of(bodies_[index].key);
    sorted_.erase(sorted_.begin() + static_cast<std::ptrdiff_t>(position));
    renumber_from(position);
    released_[index] = 1;
}

FaceMask StaticSet::internal_faces(std::uint32_t index, std::span<const std::uint32_t> absent) const {
    const StaticBody& self = bodies_.at(index);
    const auto is_absent = [absent](std::uint32_t other) { return std::ranges::binary_search(absent, other); };
    if (self.internal_faces == 0 || std::ranges::none_of(neighbours_[index], is_absent)) {
        return self.internal_faces;
    }
    std::vector<const StaticBody*> solid;
    for (const std::uint32_t other : neighbours_[index]) {
        if (!is_absent(other)) {
            solid.push_back(&bodies_[other]);
        }
    }
    return internal_faces_of(self, solid);
}

void StaticSet::overlapping(const Aabb& box, std::vector<std::uint32_t>& out) const {
    std::vector<std::uint32_t> candidates;
    const CellRange range = cells_of(box);
    if (too_wide(range)) {
        candidates.resize(bodies_.size());
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            candidates[i] = static_cast<std::uint32_t>(i);
        }
    } else {
        candidates = large_;
        for (std::int64_t x = range.low_x; x <= range.high_x; ++x) {
            for (std::int64_t z = range.low_z; z <= range.high_z; ++z) {
                const auto cell = cells_.find({static_cast<std::int32_t>(x), static_cast<std::int32_t>(z)});
                if (cell != cells_.end()) {
                    candidates.insert(candidates.end(), cell->second.begin(), cell->second.end());
                }
            }
        }
        // A body in several cells was collected several times; the index order is irrelevant here.
        std::ranges::sort(candidates);
        const auto duplicates = std::ranges::unique(candidates);
        candidates.erase(duplicates.begin(), duplicates.end());
    }
    std::erase_if(candidates, [this, &box](std::uint32_t index) {
        return released_[index] != 0 || !overlaps(bounds_[index], box);
    });
    // Ranks are unique, so this is a total order.
    std::ranges::sort(candidates, {}, [this](std::uint32_t index) { return ranks_[index]; });
    out.insert(out.end(), candidates.begin(), candidates.end());
}

}  // namespace retreat::engine_physics
