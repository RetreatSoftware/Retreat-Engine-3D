// Map zones (port of `map_zones.rs`): map pieces only where they are needed.
//
// Tag static pieces with MapZone and set the resource ActiveMapZones from a FixedUpdate system in the set
// `map_zone.systems` (after the tick's commands and input, before `physics.control`). A fixed body of an inactive
// zone does not collide and casts skip it (it is still hashed), and its entity has OutOfPhysics. A tagged entity of
// an inactive zone has HiddenByMapZone, which the renderer honours; never write its visibility for this. Moving
// bodies are never switched.
#pragma once

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace retreat::engine_api {

inline constexpr std::string_view map_zone_set = "map_zone.systems";

struct MapZone {
    std::string zone;
};

// Which zones are in the physics world and drawn. Empty (the default): every zone.
struct ActiveMapZones {  // NOLINT(bugprone-exception-escape): the implicit move of std::set may allocate
    std::optional<std::set<std::string, std::less<>>> only;

    [[nodiscard]] bool is_active(std::string_view zone) const {
        return !only.has_value() || only->contains(zone);
    }
};

struct OutOfPhysics {};
struct HiddenByMapZone {};

}  // namespace retreat::engine_api
