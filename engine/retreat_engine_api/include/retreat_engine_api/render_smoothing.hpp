// Where an entity is drawn, without touching the simulation (Rust: `RenderSmoothing`, `RemoteInterpolation`,
// `DrawnPose` in `visuals.rs`). Render only: not synced, not hashed.
//  - `DrawnPose`: the pose the engine decided to draw this frame. An entity with it is drawn between the last two
//    fixed ticks; a follow camera reads it after `drawn_pose_systems_set`.
//  - `RenderSmoothing`: a client correction's jump fades out instead of showing (add `DrawnPose` too).
//  - `RemoteInterpolation`: drawn from the server's past (`DrawnPast`, filled by the net layer), not predicted.
#pragma once

#include <map>
#include <string>
#include <string_view>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

struct DrawnPose {
    coresdk_math::Vec3 translation{};
    coresdk_math::Quat rotation{};
};

struct RenderSmoothing {
    /// Seconds after which half of a correction's jump is gone.
    float half_life = 0.05F;
    /// A jump longer than this shows at once (a teleport).
    float snap_distance = 2.0F;
};

struct RemoteInterpolation {
    bool enabled = true;
};

/// A resource: the past poses of remote entities by name, at the view time of this frame. Written by the net layer
/// before `drawn_pose_systems_set` (empty without one).
struct DrawnPast {  // NOLINT(bugprone-exception-escape): MSVC's std::map allocates when moved
    std::map<std::string, DrawnPose, std::less<>> bodies;
    // There is history at the view time, even if it holds no body: what it lacks does not exist on screen.
    bool recorded = false;
    // The net layer's, run each frame just before the poses are decided.
    void (*fill)(World&) = nullptr;
};

/// Written by the engine: a bodyless remote entity the past at the view time does not have (not yet born there, or
/// already removed). Not drawn.
struct HiddenByPast {};

/// The Update system set that decides every `DrawnPose`.
inline constexpr std::string_view drawn_pose_systems_set = "render.drawn_poses";

}  // namespace retreat::engine_api
