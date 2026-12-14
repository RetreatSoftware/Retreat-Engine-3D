// Moving a character over stairs and slopes (port of `character_motion.rs`). The engine does the geometry; the
// module still decides the velocity, gravity and jumps.
//
// Add CharacterStepping (and CharacterGround) to a Character capsule. Each tick the module sets the velocity it wants
// with PhysicsVelocitySet from the set `physics.control`; the engine then, before the physics step: leaves a body
// rising faster than a walk (a jump) alone; on walkable ground lays the horizontal velocity along the ground (no
// sliding on slopes) and keeps it down steps up to `max_step_height`; climbs such a step in front of it; does not let
// it walk up anything steeper. The vertical velocity asked for is replaced while grounded and kept in the air, so the
// module applies gravity when `grounded` is false.
#pragma once

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/net_state.hpp"

namespace retreat::engine_api {

struct CharacterStepping {
    float max_step_height = 0.0F;    // the highest step (world units) it climbs and walks down
    float max_slope_degrees = 0.0F;  // the steepest ground it stands and walks on, below 90

    static constexpr NetStateInfo net{.id = "engine.character_stepping"};
    static void net_fields(auto& self, auto&& field) {
        field("max_step_height", self.max_step_height);
        field("max_slope_degrees", self.max_slope_degrees);
    }
};

// What the character stands on, written by the engine each tick.
struct CharacterGround {
    bool grounded = false;
    coresdk_math::Vec3 normal{0.0F, 1.0F, 0.0F};  // straight up when not grounded

    static constexpr NetStateInfo net{.id = "engine.character_ground"};
    static void net_fields(auto& self, auto&& field) {
        field("grounded", self.grounded);
        field("normal", self.normal);
    }
    // The normal comes from casts against the predicted pose, so it differs in its low bits (Rust: within 0.01).
    [[nodiscard]] bool net_matches(const CharacterGround& server) const;
};

}  // namespace retreat::engine_api
