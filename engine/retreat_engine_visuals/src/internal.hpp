#pragma once

#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_visuals {

void register_visual_commands(engine_api::App& app);
void register_effects(engine_api::App& app);

/// Builds, updates and removes the shape visuals' children, then places every visual child (VisualBase + motion).
void apply_shape_visuals(engine_api::World& world);
void apply_visual_motion(engine_api::World& world);

/// EntityColor, MaterialGlow and HitFlash on the mesh parts, in this order.
void apply_entity_colors(engine_api::World& world);
void apply_material_glows(engine_api::World& world);
void apply_hit_flashes(engine_api::World& world);

/// `red`, `white` or `none`: how the parts at or below `owner` are drawn now.
[[nodiscard]] const char* flash_shown(engine_api::World& world, engine_api::Entity owner);

/// The factors the glowing parts of `owner` named `material` show now.
[[nodiscard]] std::vector<float> glow_factors(engine_api::World& world, engine_api::Entity owner,
                                              std::string_view material);

}  // namespace retreat::engine_visuals
