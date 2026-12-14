// One-shot looks: an explosion that shows once, however often the simulation replays it (Rust: visual_effects.rs).
//
// Call `VisualEffects::play` from the SIMULATION (a command or fixed-tick system), replays included. The engine shows
// each `id` once per machine (it remembers ids for effect_memory_ticks live ticks), so a rewind neither repeats nor
// loses it. Derive the id from what exploded (`<projectile>/boom`). An effect predicted by mistake cannot be taken
// back. An effect is a glowing sphere growing from nothing to `radius` over `ticks` ticks; render only. Its sound is
// a SoundEvent (sound.hpp), which follows the same rule.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/effect_time.hpp"

namespace retreat::engine_api {

struct VisualEffect {
    std::string id;
    coresdk_math::Vec3 position;
    /// The radius it grows to.
    float radius = 1.0F;
    /// sRGB 0-1.
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    /// As SphereVisual::glow.
    float glow = 0.0F;
    /// How long it lasts, in fixed ticks.
    std::uint32_t ticks = 1;
    EffectTime time = EffectTime::Present;
};

/// A resource: effects asked for since the engine last took them.
struct VisualEffects {
    std::vector<VisualEffect> requests;

    void play(VisualEffect effect) {
        requests.push_back(std::move(effect));
    }
};

/// The resources effects need (VisualEffects, NetViewTick, NetSimulatedTick), so a module or its tests can call
/// `play` without the engine's drawing. Idempotent.
void add_visual_effect_contract(App& app);

}  // namespace retreat::engine_api
