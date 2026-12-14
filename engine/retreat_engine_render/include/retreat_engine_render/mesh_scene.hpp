// Draws asset meshes with their materials into the "main" pass. Takes a plain list (no World), uploads each mesh and
// texture once (keyed by asset id, never by pointer) and drops them when the asset is gone.
//
// Shading is Bevy's standard material for what glTF assets here use: base color (times texture and vertex color),
// metallic and roughness, emissive, alpha opaque / mask / blend, double sided; suns, point lights and flat ambient
// with shadow maps (shadows.hpp), then TonyMcMapface tonemapping (scene_mesh.wgsl).
//
// Instancing: items with the same mesh, material and pipeline are one draw, their transforms in a per-instance vertex
// buffer. Draws keep the order of their first item and instances the item order, so a picture does not depend on
// asset ids. Blended items are drawn singly, far to near. Meshes outside the view are left out of the main pass.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/assets.hpp"
#include "retreat_engine_gpu/gpu_device.hpp"
#include "retreat_engine_render/lighting.hpp"
#include "retreat_engine_render/renderer.hpp"

namespace retreat::engine_render {

/// A skinned draw's joint matrices, column major: bind pose to the current pose in the space of the item's transform.
using JointPalette = std::vector<std::array<float, 16>>;

/// The palette of a skin whose mesh is placed at `placed`: inverse(placed) * joint * inverse bind, per joint.
[[nodiscard]] JointPalette joint_palette(const engine_api::GlobalTransform& placed,
                                         std::span<const engine_api::GlobalTransform> joints,
                                         std::span<const std::array<float, 16>> inverse_bind);

struct SceneItem {
    std::shared_ptr<const engine_assets::MeshAsset> mesh{};
    std::shared_ptr<const engine_assets::MaterialAsset> material{};
    engine_api::GlobalTransform transform{};
    bool casts_shadow = true;
    bool receives_shadow = true;
    /// Set for a skinned mesh that is posed; items of one skin share one. None: the mesh is drawn as it is.
    std::shared_ptr<const JointPalette> joints{};
    /// The material shader that replaces the standard look; empty: none. Until it is compiled, the standard look.
    std::string shader{};
};

/// What the last `add_to` drew.
struct MeshSceneStats {
    std::size_t visible = 0;       // items drawn into the main pass
    std::size_t draws = 0;         // main pass draw calls
    std::size_t casters = 0;       // items that cast shadows
    std::size_t caster_draws = 0;  // draw calls per shadow tile
};

class ShadowMaps;

class MeshScene {
public:
    /// Creates the pipelines. Check `device.error()` afterwards.
    explicit MeshScene(engine_gpu::GpuDevice& device);
    MeshScene(const MeshScene&) = delete;
    MeshScene& operator=(const MeshScene&) = delete;
    MeshScene(MeshScene&&) = delete;
    MeshScene& operator=(MeshScene&&) = delete;
    ~MeshScene();

    /// Frees the GPU copies of assets nothing uses any more. `add_to` does it; call it for a frame without one.
    void release_dead();
    /// Renders the shadow maps, writes this frame's uniforms and adds the draws to "main": opaque and masked items in
    /// the order given, then blended ones from far to near (equal distances keep the order given).
    void add_to(Renderer& renderer, const SceneCamera& camera, const SceneLights& lights,
                std::span<const SceneItem> items, float seconds = 0.0F);

    /// Adds the material shader `name`: `source` as translated at build time (its `name` names it in errors) and the
    /// bytes of its `@group(2) @binding(0)` uniform. It is compiled when first asked for.
    void define_shader(const std::string& name, engine_gpu::ShaderSource source, engine_gpu::ShaderSource skinned,
                       std::span<const std::byte> uniforms);
    [[nodiscard]] bool has_shader(const std::string& name) const {
        return shaders_.contains(name);
    }
    /// Whether anything has asked for `name` to be compiled.
    [[nodiscard]] bool shader_started(const std::string& name) const {
        const auto found = shaders_.find(name);
        return found != shaders_.end() && found->second.started;
    }
    /// Compiles the material again from `wgsl`, the text of its file (WebGPU only). The old look is drawn until the
    /// new one is ready, and stays when it fails.
    void reload_shader(const std::string& name, const std::string& wgsl);
    /// Where the newest compile of `name` stands; starts it when nothing has asked yet. Failed for an unknown name.
    [[nodiscard]] engine_gpu::PipelineStatus shader_status(const std::string& name);

    /// How many of the items are inside the camera's view (what `add_to` would draw), without drawing.
    [[nodiscard]] std::size_t count_visible(const Renderer& renderer, const SceneCamera& camera,
                                            std::span<const SceneItem> items);

    [[nodiscard]] const MeshSceneStats& stats() const {
        return stats_;
    }

    /// Meshes and textures on the GPU now (tests).
    [[nodiscard]] std::size_t uploaded_meshes() const {
        return meshes_.size();
    }
    [[nodiscard]] std::size_t uploaded_textures() const {
        return textures_.size();
    }

private:
    struct Mesh {
        std::weak_ptr<const engine_assets::MeshAsset> owner{};
        engine_gpu::BufferId vertices{};
        engine_gpu::BufferId indices{};
        engine_gpu::BufferId skin{};  // none for a mesh without a skin
        std::uint32_t index_count = 0;
        coresdk_math::Vec3 center{};
        float radius = 0.0F;  // of the sphere around `center`
    };
    /// A material's constants, written once into its slot of `material_uniforms_` (materials never change).
    struct Material {
        std::weak_ptr<const engine_assets::MaterialAsset> owner{};
        std::uint32_t slot = 0;
    };
    struct Texture {
        std::weak_ptr<const engine_assets::TextureAsset> owner{};
        engine_gpu::TextureId id{};
        std::uint32_t version = 0;
    };
    /// A (base, emissive) pair of texture and sampler.
    struct GroupKey {
        std::uint32_t base = 0;
        std::uint32_t base_sampler = 0;
        std::uint32_t emissive = 0;
        std::uint32_t emissive_sampler = 0;

        [[nodiscard]] auto operator<=>(const GroupKey&) const = default;
    };
    struct Group {
        engine_gpu::BindGroupId id{};
        engine_gpu::TextureId base{};
        engine_gpu::TextureId emissive{};
    };

    /// [cull: back, none, front], then the same for skinned meshes
    using ShaderPipelines = std::array<engine_gpu::PipelineId, 6>;
    struct Shader {
        engine_gpu::ShaderSource source{};
        engine_gpu::ShaderSource skinned{};
        engine_gpu::BindGroupLayoutId layout{};
        engine_gpu::BufferId uniforms{};
        engine_gpu::BindGroupId group{};
        std::optional<ShaderPipelines> ready{};
        std::optional<ShaderPipelines> building{};
        engine_gpu::PipelineStatus status{};
        bool started = false;
    };

    void build(Shader& shader);
    void advance(Shader& shader);
    void discard(const ShaderPipelines& pipelines);

    const Mesh& mesh_of(const std::shared_ptr<const engine_assets::MeshAsset>& asset);
    engine_gpu::TextureId texture_of(const engine_assets::TextureRef& ref);
    std::uint32_t sampler_of(const engine_assets::SamplerSpec& spec);
    engine_gpu::BindGroupId group_of(const engine_assets::MaterialAsset& material);
    std::uint32_t material_offset(const std::shared_ptr<const engine_assets::MaterialAsset>& asset);
    void reserve_instances(std::size_t count);
    /// Writes every palette once and returns each one's byte offset in the joint buffer.
    std::map<const JointPalette*, std::uint32_t> write_palettes(std::span<const SceneItem> items);
    void bind_frame(engine_gpu::TextureId sun_atlas, engine_gpu::TextureId lamp_atlas);

    engine_gpu::GpuDevice& device_;
    engine_gpu::BufferId frame_uniform_{};
    engine_gpu::BufferId instances_{};
    std::size_t instance_capacity_ = 0;
    engine_gpu::BufferId material_uniforms_{};
    /// The uniform buffer's bytes, kept to fill a bigger one.
    std::vector<std::byte> material_bytes_;
    std::vector<std::uint32_t> free_material_slots_;
    engine_gpu::BufferId joint_uniforms_{};
    std::size_t joint_capacity_ = 0;  // bytes
    engine_gpu::BindGroupLayoutId joint_layout_{};
    engine_gpu::VertexBufferLayout skin_layout_{};
    engine_gpu::VertexBufferLayout instance_layout_{};
    engine_gpu::BindGroupId joint_group_{};
    engine_gpu::BindGroupLayoutId frame_layout_{};
    engine_gpu::BindGroupLayoutId material_layout_{};
    engine_gpu::BindGroupLayoutId texture_layout_{};
    engine_gpu::BindGroupId frame_group_{};
    engine_gpu::TextureId bound_sun_atlas_{};
    engine_gpu::TextureId bound_lamp_atlas_{};
    engine_gpu::SamplerId shadow_sampler_{};
    engine_gpu::TextureId tonemap_{};
    engine_gpu::SamplerId tonemap_sampler_{};
    engine_gpu::BindGroupId material_group_{};
    /// [blended][cull: back, none, front]
    std::array<std::array<engine_gpu::PipelineId, 3>, 2> pipelines_{};
    std::array<std::array<engine_gpu::PipelineId, 3>, 2> skinned_pipelines_{};
    engine_gpu::TextureId white_{};
    std::vector<engine_assets::SamplerSpec> sampler_specs_;
    std::vector<engine_gpu::SamplerId> samplers_;
    std::map<std::uint64_t, Mesh> meshes_;
    std::map<std::uint64_t, Material> materials_;
    std::map<std::uint64_t, Texture> textures_;
    std::map<GroupKey, Group> groups_;
    std::map<std::string, Shader> shaders_;
    engine_gpu::VertexBufferLayout vertex_layout_{};
    std::unique_ptr<ShadowMaps> shadows_;
    MeshSceneStats stats_{};
};

}  // namespace retreat::engine_render
