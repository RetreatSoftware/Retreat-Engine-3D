// How game code and modules ask a model to play animation clips (Rust: `animation_playback.rs`). Put an
// `AnimationPlayback` on the entity of a glTF model (the one `model.spawn` creates): the clips that should play now,
// each with a weight, a speed and whether it loops. One clip is a plain animation; several are a blend.
//
// Time is simulation time: the engine advances every clip by the fixed tick, so a script gets the same pose on the
// same tick on every machine. A module that runs its own clock gives each clip its exact `time`. Poses are render
// only: not synced, not rolled back, not hashed.
//
// Layers: an `AnimationSetup` on the model may name bone masks. A clip with no mask is the base (all base clips blend
// by their weights). Clips of a mask form its layer, applied over everything below in the order the masks are listed:
// the layer replaces its joints by the sum of its clips' weights (at most 1), see `masked_layer_weight`.
//
// Clips from another file: a skinned body without animations plays the clips of `AnimationSetup::clips_from`, whose
// node tree has the same names.
#pragma once

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace retreat::engine_api {

/// Largest clip speed the engine accepts (1 is the speed the clip was made for).
inline constexpr float max_clip_speed = 4.0F;
/// Most bone masks one model may have.
inline constexpr std::size_t max_bone_masks = 8;

/// One clip of a model's current animation.
struct ClipPlayback {
    /// The clip's name in the glTF file (`Walk`). `animation.list <model>` shows them.
    std::string clip{};
    /// 0 to 1. A single clip uses 1.
    float weight = 1.0F;
    /// 0 (frozen) to `max_clip_speed`.
    float speed = 1.0F;
    /// Start again at the end. A clip that does not loop leaves the list at its end; the model keeps the pose.
    bool looping = false;
    /// The bone mask this clip plays on, or none for the whole body (the base).
    std::optional<std::string> mask{};
    /// The clip's time in seconds, set by the caller: shown exactly (wrapped or held), never advanced or removed.
    std::optional<float> time{};

    [[nodiscard]] static ClipPlayback once(std::string clip);
    [[nodiscard]] static ClipPlayback loop(std::string clip);

    [[nodiscard]] bool operator==(const ClipPlayback&) const = default;
};

/// The clips a model plays now. An empty list holds the current pose. A clip's time starts when it joins the list
/// and keeps running while it stays, so changing weights every tick never restarts it.
struct AnimationPlayback {
    std::vector<ClipPlayback> clips{};

    /// The error says what is wrong. Whether each clip exists is checked by the engine, which knows the file.
    [[nodiscard]] std::expected<void, std::string> validate() const;

    [[nodiscard]] bool operator==(const AnimationPlayback&) const = default;
};

/// A named set of joints a layer may move (`upper`: `spine_01` and every joint above it).
struct BoneMask {
    std::string name{};
    /// Node names as written in the glTF file.
    std::vector<std::string> joints{};

    [[nodiscard]] bool operator==(const BoneMask&) const = default;
};

/// How a model's animation is put together, read when its rig is built (changing it rebuilds the rig).
struct AnimationSetup {
    /// A glTF file (asset path) whose clips the model plays instead of its own.
    std::optional<std::string> clips_from{};
    /// Bottom layer first.
    std::vector<BoneMask> masks{};

    [[nodiscard]] std::expected<void, std::string> validate() const;
    /// 0 for no mask, `n` for the n-th mask, nothing for an unknown name.
    [[nodiscard]] std::optional<std::size_t> layer_of(const std::optional<std::string>& mask) const;

    [[nodiscard]] bool operator==(const AnimationSetup&) const = default;
};

/// The weight of a masked clip such that its layer replaces `layer_weight` (the sum of the layer's clip weights, at
/// most 1) of what is below it: below is one result of weight 1 and blending averages by weight. Pure.
[[nodiscard]] float masked_layer_weight(float clip_weight, float layer_weight);

}  // namespace retreat::engine_api
