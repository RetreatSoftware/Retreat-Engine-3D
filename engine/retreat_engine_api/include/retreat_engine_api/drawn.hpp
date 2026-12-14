// Whether an entity is drawn. The one rule, for meshes and lights: it and every parent of it carries none of
// RetiredEntity (a removed body waiting out the rollback window), HiddenByMapZone (a switched-off map zone),
// HiddenByPrefab (replaced by a prefab), HiddenByOutfit (a replaced part, an outfit piece not yet bound),
// HideVisuals (a game hid it) or HiddenByPast (a remote bodyless entity outside its time). A new
// reason to hide is added here and nowhere else.
#pragma once

#include <cstdint>
#include <map>

#include "retreat_engine_api/art_zones.hpp"
#include "retreat_engine_api/character_visual.hpp"
#include "retreat_engine_api/map_zones.hpp"
#include "retreat_engine_api/render_smoothing.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/visuals.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

/// Answers already worked out this frame (entities share parents). Make a new one every frame.
using DrawnCache = std::map<std::uint32_t, bool>;

[[nodiscard]] inline bool is_drawn(World& world, Entity entity, DrawnCache& cache) {
    if (const auto known = cache.find(entity.bits); known != cache.end()) {
        return known->second;
    }
    bool drawn = !world.has<RetiredEntity>(entity) && !world.has<HiddenByMapZone>(entity) &&
                 !world.has<HiddenByPrefab>(entity) && !world.has<HiddenByOutfit>(entity) &&
                 !world.has<HideVisuals>(entity) && !world.has<HiddenByPast>(entity);
    if (drawn) {
        const Entity parent = world.parent_of(entity);
        drawn = parent == Entity{} || is_drawn(world, parent, cache);
    }
    cache.emplace(entity.bits, drawn);
    return drawn;
}

}  // namespace retreat::engine_api
