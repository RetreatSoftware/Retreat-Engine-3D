#include "retreat_engine_netcore/interest_grid.hpp"

#include <algorithm>
#include <cmath>

namespace retreat::engine_netcore {
namespace {

// Columns a viewer may look at per axis before it tests the whole zone instead.
constexpr std::int64_t max_columns_per_axis = 8;

// Empty beyond grid_limit or for a number that is not finite. A column is far inside int32: |value| <= grid_limit
// and cell >= min_interest_cell.
std::optional<std::int32_t> column_of(float value, float cell) {
    if (!std::isfinite(value) || std::fabs(value) > grid_limit) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(std::floor(value / cell));
}

std::optional<std::pair<std::int32_t, std::int32_t>> columns_around(float value, float cell) {
    const auto low = column_of(value - cell, cell);
    const auto high = column_of(value + cell, cell);
    if (!low || !high || static_cast<std::int64_t>(*high) - *low + 2 >= max_columns_per_axis) {
        return std::nullopt;
    }
    return std::pair{*low - 1, *high + 1};
}

}  // namespace

InterestGrid::InterestGrid(std::span<const InterestEntity> entities, std::optional<float> radius)
    : entities_(entities), radius_(radius), base_(entities.size(), false) {
    const float reach = radius ? std::fabs(*radius) * (1.0F + engine_api::interest_hysteresis) : 0.0F;
    cell_ = reach > min_interest_cell ? reach : min_interest_cell;
    for (std::size_t index = 0; index < entities.size(); ++index) {
        const InterestEntity& entity = entities[index];
        if (entity.private_to) {
            private_[*entity.private_to].push_back(index);
        }
        if (!entity.zoned) {
            base_[index] = !entity.private_to.has_value();
            continue;
        }
        ZoneCells& cells = zones_[entity.zoned->at.zone];
        if (entity.zoned->zone_wide || !radius) {
            cells.everywhere.push_back(index);
            continue;
        }
        cells.limited.push_back(index);
        const auto x = column_of(entity.zoned->at.position.x, cell_);
        const auto z = column_of(entity.zoned->at.position.z, cell_);
        if (x && z) {
            cells.columns[{*x, *z}].push_back(index);
        } else {
            cells.outside.push_back(index);
        }
    }
}

std::vector<std::size_t> InterestGrid::candidates(std::uint32_t id,
                                                  const std::optional<engine_api::ZonePosition>& viewer) const {
    std::vector<std::size_t> found;
    const auto add = [&found](const std::vector<std::size_t>& indices) {
        found.insert(found.end(), indices.begin(), indices.end());
    };
    if (const auto own = private_.find(id); own != private_.end()) {
        add(own->second);
    }
    if (!viewer) {
        return found;
    }
    const auto zone = zones_.find(viewer->zone);
    if (zone == zones_.end()) {
        return found;
    }
    const ZoneCells& cells = zone->second;
    add(cells.everywhere);
    const auto xs = columns_around(viewer->position.x, cell_);
    const auto zs = columns_around(viewer->position.z, cell_);
    if (!xs || !zs) {
        add(cells.limited);
        return found;
    }
    for (std::int32_t x = xs->first; x <= xs->second; ++x) {
        for (std::int32_t z = zs->first; z <= zs->second; ++z) {
            if (const auto column = cells.columns.find({x, z}); column != cells.columns.end()) {
                add(column->second);
            }
        }
    }
    add(cells.outside);
    return found;
}

void InterestGrid::sort_indices(std::vector<std::size_t>& indices) {
    std::ranges::sort(indices);
}

}  // namespace retreat::engine_netcore
