// Animation playback in the engine (Rust: `animation.rs`): the `animation.*` commands and the systems that turn a
// model's `AnimationPlayback` into the local transforms of its nodes.
//
// Time is the engine's: each clip's time lives in the model's `AnimationRig`; "animation.advance" (FixedUpdate,
// after the script line) adds the fixed tick times the speed, "animation.pose" (Update) writes the pose, with the
// fixed clock's overstep for smooth motion between ticks. Replayed ticks do not advance it: a pose is render only.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/animation_playback.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/world.hpp"
#include "retreat_engine_assets/assets.hpp"

namespace retreat::engine_animation {

inline constexpr std::string_view build_rigs_system = "animation.build_rigs";
inline constexpr std::string_view advance_system = "animation.advance";
inline constexpr std::string_view pose_system = "animation.pose";

/// On a model's root once its files are loaded and match.
struct AnimationRig {  // NOLINT(bugprone-exception-escape): MSVC's std::map move allocates its head node
    /// The file whose clips play: the model's own, or `AnimationSetup::clips_from`.
    std::shared_ptr<const engine_assets::ModelData> clips{};
    /// By node index of `clips`: the model's entity the node's curves move (null: none).
    std::vector<engine_api::Entity> targets{};
    /// Further entities of a clip-file node whose name path the model has more than once.
    std::vector<std::pair<std::size_t, engine_api::Entity>> twins{};
    /// By node index of `clips`: bit `k` set when the node is in mask `k`.
    std::vector<std::uint32_t> node_masks{};
    /// Clip name -> index into `clips->animations`.
    std::map<std::string, std::size_t> names{};
    /// Clip name -> seconds since the clip joined the playback list.
    std::map<std::string, float> times{};
    /// What the rig was built from (a changed setup rebuilds it).
    engine_api::AnimationSetup setup{};
};

/// Needs the asset commands. Install id `engine.animation`.
void install_animation(engine_api::App& app, bool draws);

}  // namespace retreat::engine_animation
