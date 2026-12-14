// How a character looks and what it wears (Rust: CharacterVisual and CharacterOutfit of visuals.rs), without naming
// render types. Render only: a module derives both on every machine; nothing here is synced, hashed or rewound.
// retreat_engine_animation draws them.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/animation_playback.hpp"

namespace retreat::engine_api {

/// Drawn as a child of the entity, `<name>/visual`, instead of the entity's own mesh.
struct CharacterVisual {
    /// A glTF model in the app's assets, or none: the body's shape with a nose block towards -Z.
    std::optional<std::string> model{};
    float scale = 1.0F;
    /// Where the visual's origin sits relative to the entity.
    coresdk_math::Vec3 offset{};
    /// Rotation about the up axis, radians.
    float yaw = 0.0F;
    /// The model's animation (as AnimationPlayback::clips); empty holds the pose.
    std::vector<ClipPlayback> clips{};
    /// Where the model's clips come from and its bone masks (copied onto the model).
    AnimationSetup animation{};
};

/// How an attached model follows its character.
struct AttachmentMount {
    enum class Kind : std::uint8_t {
        Joint,    // rigid on the model's node `joint`: the attachment's origin and axes are the node's frame
        Skinned,  // every skin of the attachment is bound by joint name to the character model's joints
    };
    Kind kind = Kind::Skinned;
    std::string joint{};

    [[nodiscard]] bool operator==(const AttachmentMount&) const = default;
};

struct VisualAttachment {
    std::string model{};
    AttachmentMount mount{};

    [[nodiscard]] bool operator==(const VisualAttachment&) const = default;
};

/// What a character wears on its CharacterVisual model.
struct CharacterOutfit {
    /// Extra models, children `<name>/outfit/<number>`; a piece whose attachment stays in the list is kept.
    std::vector<VisualAttachment> attachments{};
    /// Nodes of the character's model (glTF names) that are not drawn. A name the model lacks fails the script.
    std::vector<std::string> hidden_parts{};

    [[nodiscard]] bool operator==(const CharacterOutfit&) const = default;
};

/// Set by the engine: the entity and everything below it is not drawn (a replaced body part, a piece not yet bound).
struct HiddenByOutfit {};

}  // namespace retreat::engine_api
