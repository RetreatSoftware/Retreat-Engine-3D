// A demo of what a weapon module uses (port of sandbox/src/walker_combat.rs; it is not the arena's rifle): a
// lag-compensated shot that carries the shooter's view tick, health as synced state, a dead walker hidden until it
// respawns with a teleport, and a health readout, hit counter and crosshair.
//
// - `sandbox.walker_fire <yaw> <pitch> <view_tick>`: the sender's walker shoots (left mouse button). Two hits put a
//   walker down for `down_ticks` ticks.
// - `sandbox.walker_dummy <x> <z>`: a walker nobody controls, to shoot at.
// - `assert.walker_health <name> <health>`.
#pragma once

#include <cstdint>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/net_state.hpp"

namespace retreat::sandbox {

inline constexpr std::uint32_t full_health = 100;
// Height of the eyes above the walker's center.
inline constexpr float eye_height = 0.5F;

// A walker's health: synced state.
struct WalkerHealth {
    std::uint32_t health = full_health;
    std::uint32_t hits = 0;        // shots of this walker that hit someone
    std::uint32_t down_ticks = 0;  // until it gets up; 0 while it stands
    coresdk_math::Vec3 spawn;      // where it gets up

    static constexpr engine_api::NetStateInfo net{.id = "sandbox.walker_health"};
    static void net_fields(auto& self, auto&& field) {
        field("health", self.health);
        field("hits", self.hits);
        field("down_ticks", self.down_ticks);
        field("spawn", self.spawn);
    }
};

// Damages a standing walker; one that runs out of health goes down and becomes intangible. False when `target` is
// not a standing walker.
bool hurt_walker(engine_api::World& world, engine_api::Entity target, std::uint32_t damage);

void install_walker_combat(engine_api::App& app);
void install_walker_rocket(engine_api::App& app);

}  // namespace retreat::sandbox
