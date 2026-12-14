// Character visuals and outfits (Rust: the CharacterVisual part of visuals.rs, and character_outfit.rs).
//  - The visual is a child `<name>/visual` (a glTF model, or the body's shape with a nose) that replaces the entity's
//    own mesh.
//  - An outfit piece is a model child `<name>/outfit/<n>` of the visual, hidden until bound. A rigid piece is moved
//    onto a node of the character; a skinned one has its skins' joints replaced by the character's joints of the same
//    glTF names (same skeleton and rest pose: its inverse bind matrices stay its own).
//
// Commands: `visual.set_character|use_clips|play|attach|hide_part|clear_outfit`,
// `assert.visual_ready|outfit_ready|part_hidden`.
#pragma once

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/character_visual.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_animation {

inline constexpr std::string_view visual_name_suffix = "/visual";
inline constexpr std::string_view outfit_name_part = "outfit";
/// The Update system that builds visuals (before rigs are built) and the one that binds outfits (after).
inline constexpr std::string_view build_visuals_system = "character.build_visuals";
inline constexpr std::string_view build_outfits_system = "character.build_outfits";

/// For each wanted attachment, the index of an equal old one it keeps (each old one kept at most once).
[[nodiscard]] std::vector<std::optional<std::size_t>> kept_pieces(
    const std::vector<engine_api::VisualAttachment>& old, const std::vector<engine_api::VisualAttachment>& wanted);

/// The built visual child of `owner`, or a null entity.
[[nodiscard]] engine_api::Entity visual_child_of(engine_api::World& world, engine_api::Entity owner);

/// `draws` false (--no-render): the commands work on the components but no looks are built. Called by
/// install_animation.
void install_characters(engine_api::App& app, bool draws);

}  // namespace retreat::engine_animation
