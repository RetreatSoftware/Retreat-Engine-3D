// The shadow atlases and their passes: one for the sun's cascades (2048 texels a tile, 2x2 when there are four), one
// for the shadowed lamps (six 1024 texel faces each). Depth is reversed and cleared to 0.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "retreat_engine_gpu/gpu_device.hpp"
#include "retreat_engine_render/lighting.hpp"

namespace retreat::engine_render {

inline constexpr std::uint32_t sun_tile_size = 2048;
inline constexpr std::uint32_t lamp_tile_size = 1024;

/// Columns and rows of the lamp atlas for `lamps` (0 to 2) shadowed lamps; 1 x 1 for none.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> lamp_atlas_tiles(std::size_t lamps);

class ShadowMaps {
public:
    ShadowMaps(engine_gpu::GpuDevice& device, const std::vector<engine_gpu::VertexBufferLayout>& vertices,
               const engine_gpu::VertexBufferLayout& skin, engine_gpu::BindGroupLayoutId material_layout,
               engine_gpu::BindGroupLayoutId texture_layout, engine_gpu::BindGroupLayoutId joint_layout);

    /// The shadow pipeline for a cull mode (0 back, 1 none, 2 front).
    [[nodiscard]] engine_gpu::PipelineId pipeline(std::size_t cull, bool skinned) const {
        return skinned ? skinned_pipelines_.at(cull) : pipelines_.at(cull);
    }

    /// Draws `casters` (their pipeline from `pipeline`, groups 1 and 2 set) into every cascade and lamp face. The
    /// atlases are (re)made to fit; unused ones are 1 x 1 placeholders.
    void render(std::span<const Cascade> cascades, std::span<const LampLight> lamps,
                std::span<const engine_gpu::Draw> casters);

    [[nodiscard]] engine_gpu::TextureId sun_atlas() const {
        return sun_.id;
    }
    [[nodiscard]] engine_gpu::TextureId lamp_atlas() const {
        return lamp_.id;
    }

private:
    struct Atlas {
        engine_gpu::TextureId id{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };

    void fit(Atlas& atlas, std::uint32_t width, std::uint32_t height);

    engine_gpu::GpuDevice& device_;
    engine_gpu::BufferId tiles_{};
    engine_gpu::BindGroupId tile_group_{};
    std::array<engine_gpu::PipelineId, 3> pipelines_{};
    std::array<engine_gpu::PipelineId, 3> skinned_pipelines_{};
    Atlas sun_{};
    Atlas lamp_{};
};

}  // namespace retreat::engine_render
