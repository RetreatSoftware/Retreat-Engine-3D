// Draws what the contract's visuals.hpp and visual_effects.hpp describe (Rust: visuals.rs, hit_flash.rs,
// material_glow.rs, visual_effects.rs and the disc, rect and crystal files). Render only: nothing here changes the
// simulation.
//  - A shape visual is a child entity `<name>/sphere|box|crystal|disc|rect` with a MeshRenderer.
//  - Colors, glow and hit flash give a mesh part its own material (copy on write); shared materials are never edited.
//    A part drawn with a shader material (MeshRenderer::shader) is left alone.
//  - HideVisuals needs nothing here: the renderer skips hidden entities and all below them.
#pragma once

#include <string_view>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/visuals.hpp"

namespace retreat::engine_visuals {

/// The Update set of every system that turns visual components into meshes and materials. A system that builds parts
/// of a look (a character's model) runs before it.
inline constexpr std::string_view visuals_set = "visuals.apply";

/// On a child built for a visual: where it sits relative to its owner before any VisualMotion.
struct VisualBase {
    engine_api::Transform transform;
};

/// A mesh part EntityColor leaves alone (the nose of a plain character shape).
struct KeepsColor {};

/// Where `base` (relative to the entity) is `seconds` into the motion.
[[nodiscard]] engine_api::Transform motion_applied(const engine_api::VisualMotion& motion,
                                                   const engine_api::Transform& base, double seconds);

/// `visual.*`, `assert.disc|ground_rect|hit_flash|material_glow`, `effect.play`, `assert.effects_played|
/// effect_visible`. `draws` false (--no-render): the commands work on the components but no looks are built.
/// Install id `engine.visuals`; needs install_engine_commands and the asset components.
void install_visuals(engine_api::App& app, bool draws);

}  // namespace retreat::engine_visuals
