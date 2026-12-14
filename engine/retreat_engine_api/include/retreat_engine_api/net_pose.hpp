// The synced pose of an entity without a physics body: a projectile, a pickup (port of `net_pose.rs`).
//
// A module moves such an entity by writing NetPose in FixedUpdate (or a command). The engine registers it as net
// state (rolled back, replicated, predicted) and copies it into `Transform` after every tick and every correction.
// An entity with a PhysicsBody does not use it (bodies replicate their own pose).
#pragma once

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/net_state.hpp"

namespace retreat::engine_api {

struct NetPose {
    coresdk_math::Vec3 translation{};
    coresdk_math::Quat rotation{};

    static constexpr NetStateInfo net{.id = "engine.pose"};
    static void net_fields(auto& self, auto&& field) {
        field("translation", self.translation);
        field("rotation", self.rotation);
    }
    // Within a millimetre and a milliradian of the server's: no correction.
    [[nodiscard]] bool net_matches(const NetPose& server) const;
};

// Copies every live NetPose into its entity's Transform (the system `net.pose_sync`; also after a correction).
void sync_net_poses(World& world);

}  // namespace retreat::engine_api
