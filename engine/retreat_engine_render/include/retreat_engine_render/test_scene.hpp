// The renderer's proof scene, used by the sandbox commands and the verify scripts until R2 brings real meshes: the
// lit cube of task E3, a field of meshes with textures, shadows and a see-through pane, and many instanced cubes.
// Everything is a function of the arguments, so a scripted picture is the same on every run.
#pragma once

#include <array>
#include <cstdint>

#include "retreat_engine_gpu/gpu_device.hpp"
#include "retreat_engine_render/renderer.hpp"

namespace retreat::engine_render {

struct TestSceneParams {
    bool cube = true;
    bool field = false;
    std::uint32_t instances = 0;
    /// Radians the moving things have turned.
    float angle = 0.0F;
};

/// The most instanced cubes the scene holds.
inline constexpr std::uint32_t max_test_instances = 20000;

class TestScene {
public:
    /// Creates the buffers, textures and pipelines. Check `device.error()` afterwards.
    explicit TestScene(engine_gpu::GpuDevice& device);

    /// Writes this frame's uniforms and adds the draws to the renderer's passes.
    void add_to(Renderer& renderer, const TestSceneParams& params);

private:
    struct Mesh {
        engine_gpu::BufferId vertices{};
        engine_gpu::BufferId indices{};
        std::uint32_t index_count = 0;
    };

    void create_textures();
    void create_instances(std::uint32_t count);
    void bind_shadow_map(const Renderer& renderer);

    engine_gpu::GpuDevice& device_;
    Mesh cube_{};
    Mesh sphere_{};
    engine_gpu::BufferId frame_uniform_{};
    engine_gpu::BufferId object_uniforms_{};
    engine_gpu::BufferId instance_buffer_{};
    std::uint32_t instance_capacity_ = 0;
    std::array<engine_gpu::TextureId, 3> textures_{};
    engine_gpu::SamplerId albedo_sampler_{};
    engine_gpu::SamplerId shadow_sampler_{};
    engine_gpu::BindGroupLayoutId frame_layout_{};
    engine_gpu::BindGroupLayoutId lit_frame_layout_{};
    engine_gpu::BindGroupLayoutId object_layout_{};
    engine_gpu::BindGroupLayoutId texture_layout_{};
    engine_gpu::BindGroupId frame_group_{};
    engine_gpu::BindGroupId lit_frame_group_{};
    engine_gpu::BindGroupId object_group_{};
    std::array<engine_gpu::BindGroupId, 3> texture_groups_{};
    engine_gpu::PipelineId mesh_pipeline_{};
    engine_gpu::PipelineId pane_pipeline_{};
    engine_gpu::PipelineId shadow_pipeline_{};
    engine_gpu::PipelineId instanced_pipeline_{};
    /// The graph generation `lit_frame_group_` was made for.
    std::uint64_t shadow_generation_ = 0;
};

}  // namespace retreat::engine_render
