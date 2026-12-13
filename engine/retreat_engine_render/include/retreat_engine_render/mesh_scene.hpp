// Draws asset meshes with their materials into the "main" pass. Takes a plain list (no World), uploads each mesh and
// texture once (keyed by asset id, never by pointer) and drops them when the asset is gone.
//
// Shading is a small PBR subset: base color (times texture and vertex color), metallic and roughness (GGX), emissive,
// alpha opaque / mask / blend, double sided. One sun and a flat ambient light: the light and camera components are
// task R3's, as are shadows from these meshes.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/assets.hpp"
#include "retreat_engine_gpu/gpu_device.hpp"
#include "retreat_engine_render/renderer.hpp"

namespace retreat::engine_render {

struct SceneCamera {
    /// The Rust sandbox's camera.
    coresdk_math::Vec3 eye{-2.5F, 4.5F, 9.0F};
    coresdk_math::Vec3 target{};
    float fov_y_degrees = 45.0F;
    float near_plane = 0.1F;
    float far_plane = 1000.0F;
};

struct SceneLight {
    /// From a surface to the sun; any length.
    coresdk_math::Vec3 to_sun{4.0F, 8.0F, 4.0F};
    /// Linear. 1 lights a white surface facing the sun to white.
    coresdk_math::Vec3 sun{0.85F, 0.85F, 0.85F};
    coresdk_math::Vec3 ambient{0.3F, 0.3F, 0.3F};
};

struct SceneItem {
    std::shared_ptr<const engine_assets::MeshAsset> mesh{};
    std::shared_ptr<const engine_assets::MaterialAsset> material{};
    engine_api::GlobalTransform transform{};
};

class MeshScene {
public:
    /// Creates the pipelines. Check `device.error()` afterwards.
    explicit MeshScene(engine_gpu::GpuDevice& device);

    /// Writes this frame's uniforms and adds the draws to "main": opaque and masked items in the order given, then
    /// blended ones from far to near (equal distances keep the order given).
    void add_to(Renderer& renderer, const SceneCamera& camera, const SceneLight& light,
                std::span<const SceneItem> items);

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
        std::uint32_t index_count = 0;
        coresdk_math::Vec3 center{};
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

    void release_dead();
    const Mesh& mesh_of(const std::shared_ptr<const engine_assets::MeshAsset>& asset);
    engine_gpu::TextureId texture_of(const engine_assets::TextureRef& ref);
    std::uint32_t sampler_of(const engine_assets::SamplerSpec& spec);
    engine_gpu::BindGroupId group_of(const engine_assets::MaterialAsset& material);
    void reserve_objects(std::size_t count);

    engine_gpu::GpuDevice& device_;
    engine_gpu::BufferId frame_uniform_{};
    engine_gpu::BufferId object_uniforms_{};
    std::size_t object_capacity_ = 0;
    engine_gpu::BindGroupLayoutId frame_layout_{};
    engine_gpu::BindGroupLayoutId object_layout_{};
    engine_gpu::BindGroupLayoutId texture_layout_{};
    engine_gpu::BindGroupId frame_group_{};
    engine_gpu::BindGroupId object_group_{};
    /// [blended][cull: back, none, front]
    std::array<std::array<engine_gpu::PipelineId, 3>, 2> pipelines_{};
    engine_gpu::TextureId white_{};
    std::vector<engine_assets::SamplerSpec> sampler_specs_;
    std::vector<engine_gpu::SamplerId> samplers_;
    std::map<std::uint64_t, Mesh> meshes_;
    std::map<std::uint64_t, Texture> textures_;
    std::map<GroupKey, Group> groups_;
};

}  // namespace retreat::engine_render
