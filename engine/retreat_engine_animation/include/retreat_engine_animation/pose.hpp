// The pure rules of playback: what time a clip shows, what a curve holds at a time, and how the listed clips blend.
// The blend order and weights are Bevy 0.20's animation graph as the Rust build used it (`build_layered_graph`):
// base clips are a running weighted average in clip-name order; then each mask layer, in setup order, averages its
// clips (name order) into what is below, which counts as one result of weight 1. A property no playing clip moves is
// left alone.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "retreat_engine_api/animation_playback.hpp"
#include "retreat_engine_assets/assets.hpp"

namespace retreat::engine_animation {

/// xyz (translation, scale) or xyzw (rotation).
using CurveValue = std::array<float, 4>;

/// The time to show for a clip whose own time is `time`: loops wrap, others hold just before the end.
[[nodiscard]] float clip_pose_time(float time, float duration, bool looping);

/// True when a clip that does not loop has played to its end on the engine's clock (never with a caller's time).
[[nodiscard]] bool one_shot_finished(const engine_api::ClipPlayback& clip, float time, float duration);

/// The channel's value at `time` (held before the first key and after the last).
[[nodiscard]] CurveValue sample_channel(const engine_assets::AnimationChannel& channel, float time);

struct LayerWeight {
    std::size_t layer = 0;
    float weight = 0.0F;
};

/// Each listed clip's layer and blend weight: base clips their own, masked clips their share of their layer.
[[nodiscard]] std::vector<LayerWeight> layer_weights(std::span<const engine_api::ClipPlayback> clips,
                                                     const engine_api::AnimationSetup& setup);

/// One clip being shown.
struct PlayingClip {
    const engine_assets::ModelAnimation* animation = nullptr;
    float time = 0.0F;
    LayerWeight layer{};
};

/// What the playing clips give one node; unset properties keep what the node has.
struct NodePose {
    std::optional<CurveValue> translation{};
    std::optional<CurveValue> rotation{};
    std::optional<CurveValue> scale{};
};

/// The blended pose of every node the clips move (indexed like the clip file's nodes; `node_count` of them).
/// `node_masks[node]` has bit `k` set when the node is in mask `k` (masks of the setup, in order). `clips` are in
/// clip-name order.
[[nodiscard]] std::vector<NodePose> blend_pose(std::span<const PlayingClip> clips,
                                               std::span<const std::uint32_t> node_masks, std::size_t node_count,
                                               std::size_t mask_count);

/// Which nodes of `model` each node of the clip file `clips` drives, by the path of glTF names from the clip file's
/// animation root (the first scene root with an animated node) to the model's node of that name, at any depth.
[[nodiscard]] std::expected<std::vector<std::vector<std::uint32_t>>, std::string> match_clip_nodes(
    const engine_assets::ModelData& model, const engine_assets::ModelData& clips);

}  // namespace retreat::engine_animation
