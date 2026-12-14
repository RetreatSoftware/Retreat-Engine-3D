// Which entities of one broadcast a client may see, looked up by cells instead of testing every entity for every
// client (port of net/interest_grid.rs). The rule is the contract's pure is_interesting plus NetPrivateTo (only the
// owner) and NetZoneWide (no radius); the grid only chooses which entities to test.
//
// Per zone, zoned entities sit in columns of `cell` metres on x and z. The cell is the farthest reach,
// radius * (1 + interest_hysteresis), at least min_interest_cell, so a viewer looks at the 3 x 3 columns around it
// plus one column of margin for rounding. Zone-wide entities and, without a radius, every entity of the zone are in
// the zone's list. Positions beyond grid_limit or not finite are always tested, so no number can hide an entity.
//
// std::map only: nothing here depends on hash order.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/net_interest.hpp"

namespace retreat::engine_netcore {

inline constexpr float min_interest_cell = 1.0F;
inline constexpr float grid_limit = 1.0e6F;

struct ZonedPlace {
    engine_api::ZonePosition at;
    bool zone_wide = false;
};

// One entity of a broadcast, as interest sees it.
struct InterestEntity {
    std::optional<std::uint32_t> private_to;
    std::optional<ZonedPlace> zoned;
};

// What one client may see: a flag per entity (in the order given to the grid) and the zoned entities among them
// (ascending: its `seen` set next time).
struct InterestAudience {
    std::vector<bool> visible;
    std::vector<std::size_t> zoned_visible;

    bool operator==(const InterestAudience&) const = default;
};

class InterestGrid {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    // `entities` (and the zone names in it) must outlive the grid.
    InterestGrid(std::span<const InterestEntity> entities, std::optional<float> radius);

    // What client `id`, whose viewer is `viewer`, may see. `was_seen(index)`: it got that zoned entity last time.
    template <class WasSeen>
    [[nodiscard]] InterestAudience audience(std::uint32_t id, const std::optional<engine_api::ZonePosition>& viewer,
                                            const WasSeen& was_seen) const {
        InterestAudience result{.visible = base_, .zoned_visible = {}};
        for (const std::size_t index : candidates(id, viewer)) {
            const InterestEntity& entity = entities_[index];
            if ((entity.private_to.has_value() && *entity.private_to != id) || result.visible[index]) {
                continue;
            }
            if (!entity.zoned.has_value()) {
                result.visible[index] = true;
                continue;
            }
            const std::optional<float> radius = entity.zoned->zone_wide ? std::nullopt : radius_;
            if (engine_api::is_interesting(entity.zoned->at, viewer, radius, was_seen(index))) {
                result.visible[index] = true;
                result.zoned_visible.push_back(index);
            }
        }
        sort_indices(result.zoned_visible);
        return result;
    }

private:
    using Column = std::pair<std::int32_t, std::int32_t>;
    struct ZoneCells {
        std::vector<std::size_t> everywhere;  // the radius does not limit these
        std::map<Column, std::vector<std::size_t>> columns;
        std::vector<std::size_t> outside;  // limited, but beyond grid_limit or not finite
        std::vector<std::size_t> limited;  // all the limited ones: the fallback without columns
    };

    // The client's private entities and, with a viewer, everything near it.
    [[nodiscard]] std::vector<std::size_t> candidates(std::uint32_t id,
                                                      const std::optional<engine_api::ZonePosition>& viewer) const;
    static void sort_indices(std::vector<std::size_t>& indices);

    std::span<const InterestEntity> entities_;
    std::optional<float> radius_;
    float cell_ = min_interest_cell;
    std::map<std::string_view, ZoneCells> zones_;
    std::vector<bool> base_;  // unzoned and not private: every client sees them
    std::map<std::uint32_t, std::vector<std::size_t>> private_;
};

}  // namespace retreat::engine_netcore
