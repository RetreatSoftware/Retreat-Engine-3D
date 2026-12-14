// The data of loaded assets and the components that put them on entities. No GPU objects here: the renderer keys
// its uploads on `id` (never on a pointer, which is reused after a free) and `version` (bumped when a texture's
// pixels change).
//
// Meshes and materials are immutable once published: changing one entity's look gives it a new MaterialAsset and
// leaves everyone sharing the old one alone (copy on write).
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "retreat_engine_api/entity.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_gpu/gpu_types.hpp"
#include "retreat_engine_gpu/image.hpp"

namespace retreat::engine_assets {

/// A new id, unique in the process. Atomic: the loader thread makes assets too. Ids order nothing that matters.
[[nodiscard]] std::uint64_t next_asset_id();

enum class AssetState : std::uint8_t { Loading, Ready, Failed };

struct TextureAsset {
    std::uint64_t id = next_asset_id();
    std::uint32_t version = 0;
    AssetState state = AssetState::Loading;
    /// The normalized file path, empty for an image embedded in a model.
    std::string path{};
    std::string error{};
    /// The mip chain, at most max_texture_size at level 0. The renderer takes it when it uploads (empty after).
    std::vector<engine_gpu::MipLevel> levels{};
};

inline constexpr std::uint16_t prefab_anisotropy = 16;

struct SamplerSpec {
    engine_gpu::Filter filter = engine_gpu::Filter::Linear;
    engine_gpu::Filter mip_filter = engine_gpu::Filter::Linear;
    engine_gpu::AddressMode address_u = engine_gpu::AddressMode::ClampToEdge;
    engine_gpu::AddressMode address_v = engine_gpu::AddressMode::ClampToEdge;
    /// Used only when both filters are linear.
    std::uint16_t anisotropy = 8;

    [[nodiscard]] bool operator==(const SamplerSpec&) const = default;
};

struct TextureRef {
    /// Null: no texture. While it is still loading (or failed) the material draws as if white.
    std::shared_ptr<TextureAsset> texture{};
    SamplerSpec sampler{};
};

enum class AlphaMode : std::uint8_t { Opaque, Mask, Blend };

struct MaterialAsset {
    std::uint64_t id = next_asset_id();
    std::string name{};
    /// Linear RGBA (glTF factors are linear; command colors are converted).
    std::array<float, 4> base_color{1.0F, 1.0F, 1.0F, 1.0F};
    TextureRef base_texture{};
    float metallic = 0.0F;
    float roughness = 0.5F;
    /// Linear RGB, already multiplied by KHR_materials_emissive_strength.
    std::array<float, 3> emissive{0.0F, 0.0F, 0.0F};
    TextureRef emissive_texture{};
    AlphaMode alpha_mode = AlphaMode::Opaque;
    float alpha_cutoff = 0.5F;
    bool double_sided = false;
    /// Drawn in `base_color` (and texture) alone: no light, shadow or emissive (flat warnings on the ground, hit
    /// flash).
    bool unlit = false;
};

/// The GPU vertex: keep in step with the mesh pipeline's layout.
struct Vertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{0.0F, 1.0F, 0.0F};
    std::array<float, 2> uv{};
    /// Linear, multiplied with the base color.
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
};

struct SkinWeights {
    std::array<std::uint16_t, 4> joints{};
    std::array<float, 4> weights{};
};

struct MeshAsset {
    std::uint64_t id = next_asset_id();
    /// What is drawn. A skinned mesh holds the file's vertices (the bind pose); the GPU poses them by their joints.
    std::vector<Vertex> vertices{};
    std::vector<std::uint32_t> indices{};
    /// Skinned meshes only: per vertex, the joints (indices into the skin's joint list) and weights (sum 1).
    std::vector<SkinWeights> skin{};
};

struct ModelPrimitive {
    /// Bevy's name: `<mesh>.<material>`, or the mesh name (`Mesh` when unnamed).
    std::string name{};
    std::shared_ptr<const MeshAsset> mesh{};
    std::shared_ptr<MaterialAsset> material{};
    /// Index into ModelData::skins, or -1.
    int skin = -1;
};

struct ModelNode {
    /// The file's name, or `GltfNode<index>`.
    std::string name{};
    engine_api::Transform local{};
    std::vector<std::uint32_t> children{};
    std::vector<ModelPrimitive> primitives{};
};

struct ModelSkin {
    std::vector<std::uint32_t> joints{};                // node indices
    std::vector<std::array<float, 16>> inverse_bind{};  // column major
};

enum class AnimationPath : std::uint8_t { Translation, Rotation, Scale };
enum class Interpolation : std::uint8_t { Linear, Step, CubicSpline };

/// One curve: the keys of one property of one node.
struct AnimationChannel {
    std::uint32_t node = 0;  // index into ModelData::nodes
    AnimationPath path = AnimationPath::Translation;
    Interpolation interpolation = Interpolation::Linear;
    std::vector<float> times{};  // seconds, never decreasing
    /// xyz (translation, scale) or xyzw (rotation). Cubic splines hold three per key: in tangent, value, out tangent.
    std::vector<std::array<float, 4>> values{};
};

struct ModelAnimation {
    std::string name{};
    float duration = 0.0F;
    std::vector<AnimationChannel> channels{};
};

/// The most joints one skin may have (the joint matrices of a draw fill one uniform block).
inline constexpr std::size_t max_skin_joints = 256;

/// One glTF file: every node (by file index), and the roots of scene 0.
struct ModelData {
    std::string scene_name{};
    std::vector<std::uint32_t> roots{};
    std::vector<ModelNode> nodes{};
    std::vector<ModelSkin> skins{};
    /// Named animations, sorted by name (of two with one name the later wins).
    std::vector<ModelAnimation> animations{};
    /// Every texture the materials use, each once.
    std::vector<std::shared_ptr<TextureAsset>> textures{};
};

// ---- components ----
/// Beside a MeshRenderer of a skinned mesh: the entities of its skin's joints, in the skin's order.
struct SkinnedMesh {
    std::shared_ptr<const ModelSkin> skin{};
    std::vector<engine_api::Entity> joints{};
};

/// Draws `mesh` at the entity's GlobalTransform, or at `placed_by`'s when that is set (a skinned mesh is placed by
/// its model's root, whatever node it hangs on).
struct MeshRenderer {
    std::shared_ptr<const MeshAsset> mesh{};
    std::shared_ptr<const MaterialAsset> material{};
    engine_api::Entity placed_by{};
    bool casts_shadow = true;
    bool receives_shadow = true;
    /// The shader material drawn instead of `material` (`shader.apply`); empty: none.
    std::string shader{};
};

/// On the entity of a glTF node: which node of which file it came from (names lose this under `<model>/`).
struct GltfNode {
    engine_api::Entity model{};
    std::uint32_t index = 0;
    std::string original_name{};
};

/// On a model's root once it arrived: the file it came from.
struct ModelInstance {
    std::shared_ptr<const ModelData> data{};
};

}  // namespace retreat::engine_assets
