// A demo character controller (port of sandbox/src/walker.rs): analog input sent as a command line per tick, an
// upright character body that climbs steps and slopes, a velocity the game sets, and looks derived from synced state
// on each machine.
//
// - `sandbox.walker_spawn <x> <z>`: the sender's character (`walker_<client id>`, or `walker_local`).
// - `sandbox.walker_input <move_x> <move_z> <yaw> <jump 0|1>`: the sender's input for a tick.
// - Keys W A S D (axes `walk_x`, `walk_z`), Space (`walk_jump`), mouse look turns.
#pragma once

#include <cstdint>
#include <optional>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net_state.hpp"

namespace retreat::sandbox {

// A character's synced state.
struct Walker {
    std::optional<std::uint32_t> owner;
    float move_x = 0.0F;
    float move_z = 0.0F;
    float yaw = 0.0F;
    bool jump = false;

    static constexpr engine_api::NetStateInfo net{.id = "sandbox.walker"};
    static void net_fields(auto& self, auto&& field) {
        field("owner", self.owner);
        field("move_x", self.move_x);
        field("move_z", self.move_z);
        field("yaw", self.yaw);
        field("jump", self.jump);
    }
};

// This machine's view angle (not synced: it travels with every input).
struct WalkerAim {
    float yaw = 0.0F;
};

// The live walker of `owner`.
[[nodiscard]] std::optional<engine_api::Entity> walker_of(engine_api::World& world, std::optional<std::uint32_t> owner);
// Spawns the walker of `owner` standing at (x, z).
[[nodiscard]] engine_api::CommandResult spawn_walker(engine_api::World& world, const engine_api::CommandArgs& args,
                                                     std::optional<std::uint32_t> owner, float x, float z);

// Requires the physics app (install_physics_app).
void install_walker(engine_api::App& app);

}  // namespace retreat::sandbox
