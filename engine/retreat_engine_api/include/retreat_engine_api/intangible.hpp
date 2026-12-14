// Switching an entity's collisions off (port of `intangible.rs`): a dead player that others walk through.
//
// While an entity with a PhysicsBody is Intangible, moving bodies pass through it and every cast ignores it. It still
// collides with fixed bodies, so it keeps resting on the ground. Set it in a command or a FixedUpdate system.
#pragma once

#include "retreat_engine_api/net_state.hpp"

namespace retreat::engine_api {

struct Intangible {
    static constexpr NetStateInfo net{.id = "engine.intangible"};
};

}  // namespace retreat::engine_api
