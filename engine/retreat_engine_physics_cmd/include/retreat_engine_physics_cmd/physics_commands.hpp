// The physics world as an app resource and the commands of the Rust build that work on it:
// `physics.spawn_box|spawn_wall|spawn_character|set_velocity|set_intangible|raycast` and
// `assert.ray_hit|ray_miss|ball_cast_hit|arc_hits`, with the Rust ids, arguments and messages.
//
// A body is added straight to the world, keyed by its name; no entity is created yet. Task P5 (PhysicsBody) puts
// entities in front of this world.
#pragma once

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_physics/world.hpp"

namespace retreat::engine_physics_cmd {

struct PhysicsScene {  // NOLINT(bugprone-exception-escape): the implicit move of its vectors may allocate
    engine_physics::World world;
};

// Inserts PhysicsScene, the step (system `physics.step`, FixedUpdate, after the script's line) and the commands.
// Requires `engine_core::install_engine_commands`. A second call does nothing but report a double install.
void install_physics_commands(engine_api::App& app);

}  // namespace retreat::engine_physics_cmd
