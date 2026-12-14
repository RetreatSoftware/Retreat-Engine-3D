// How game code and modules change what an entity looks like, without naming render types (Rust: visuals.rs). The
// engine (retreat_engine_visuals) draws them. ALL ARE RENDER ONLY: they change nothing in the simulation, are not
// synced, hashed or rewound; a module derives them from synced state on each machine. Colors are sRGB 0-1.
//
// A shape visual is drawn as a child of the entity (`<name>/sphere`, `/box`, `/crystal`, `/disc`, `/rect`) and
// vanishes when the component is removed. An app that never draws (--no-render) builds none; the components and the
// `assert.disc` / `assert.ground_rect` commands work all the same.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_coresdk_math/vec2.hpp"
#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_api {

/// A plain sphere drawn at the entity. EntityColor on the same entity overrides `color`.
struct SphereVisual {
    float radius = 0.5F;
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    /// Light the sphere gives off itself: 0 is lit by the scene only, 1 and more looks glowing (and casts no shadow).
    float glow = 0.0F;
};

/// A plain box drawn at the entity (a pickup).
struct BoxVisual {
    /// Width, height and depth.
    coresdk_math::Vec3 size{1.0F, 1.0F, 1.0F};
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    float glow = 0.0F;
};

/// One pointed, faceted crystal shard drawn at the entity: a six-sided prism ending in a pyramid tip, flat shaded.
/// Centred like a BoxVisual: the base is at -size.y / 2, the tip at +size.y / 2.
struct CrystalVisual {
    /// Width (local X), height (base to tip) and depth (local Z), metres.
    coresdk_math::Vec3 size{1.0F, 1.0F, 1.0F};
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    float glow = 0.0F;

    [[nodiscard]] std::expected<void, std::string> validate() const;
};

/// A flat, see-through disc (or ring) lying level at the entity's place: a warning circle on the ground. Unlit, both
/// sides, no shadow. Place the entity a few centimetres above the floor.
struct DiscVisual {
    /// Outer radius, metres.
    float radius = 1.0F;
    /// 0 draws a full disc; more draws a ring from here to `radius`.
    float inner_radius = 0.0F;
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    /// 0 invisible to 1 solid.
    float opacity = 1.0F;

    [[nodiscard]] std::expected<void, std::string> validate() const;
};

/// A flat, see-through rectangle lying level at the entity's place, turned with the entity's rotation about the up
/// axis: `size.x` across local X, `size.y` along local Z, centred. Drawn like DiscVisual.
struct GroundRectVisual {
    /// Width (local X) and length (local Z), metres.
    coresdk_math::Vec2 size{1.0F, 1.0F};
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    float opacity = 1.0F;

    [[nodiscard]] std::expected<void, std::string> validate() const;
};

/// Colors the entity and everything below it (a model's parts too); a texture is tinted. Removing the component keeps
/// the last color.
struct EntityColor {
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
};

/// With EntityColor: replace the look instead of tinting it, by dropping the color texture. Removing it does not bring
/// the texture back.
struct EntityColorFlat {};

/// Not drawn (with everything below it) while present: a dead player. It stays in the simulation and casts still hit
/// it.
struct HideVisuals {};

/// Turns and bobs the visual children of an entity (sphere, box, crystal, disc, rect, character) around its up axis,
/// on the fixed clock. The entity itself does not move.
struct VisualMotion {
    /// Radians per second about the up axis.
    float turn = 0.0F;
    /// How far above and below its place it moves.
    float bob_height = 0.0F;
    /// Seconds for one bob up and down; 0 does not bob.
    float bob_seconds = 0.0F;

    [[nodiscard]] std::expected<void, std::string> validate() const;
};

/// Seconds a HitFlash draws the entity flat red, then flat white.
inline constexpr float hit_flash_red_seconds = 0.1F;
inline constexpr float hit_flash_white_seconds = 0.1F;

/// "This was just hit": the entity and everything below it is drawn flat red, then flat white, then as before. Add it
/// again (a fresh value) to restart; the engine removes it when over.
struct HitFlash {
    /// Written by the engine once it has started the flash; leave it false.
    bool started = false;
};

enum class HitFlashPhase : std::uint8_t { Red, White };

/// The phase `seconds` after the hit, or empty when the flash is over.
[[nodiscard]] std::optional<HitFlashPhase> hit_flash_phase(float seconds);

/// How bright one named glTF material of the entity's model shines: `factor` times its own emissive light.
struct MaterialGlowFactor {
    std::string material;
    float factor = 1.0F;
};

/// Scales the emissive light of named materials of the model at or below the entity. Each matching part gets its own
/// copy of its material. A part in a HitFlash keeps flashing and takes the glow back after. Not combined with
/// EntityColor on the same model.
struct MaterialGlow {
    std::vector<MaterialGlowFactor> factors;

    /// The factor wanted for `material`, if it is listed.
    [[nodiscard]] std::optional<float> factor_of(std::string_view material) const;
};

}  // namespace retreat::engine_api
