#include "shadows.hpp"

#include <cstring>
#include <vector>

#include "render_shaders_generated.hpp"
#include "retreat_engine_render/renderer.hpp"

namespace retreat::engine_render {

using engine_gpu::BufferUsage;
using engine_gpu::CullMode;
using engine_gpu::Draw;
using engine_gpu::LoadOp;

namespace {

// shadow_mesh.wgsl's Tile.
struct TileData {
    std::array<float, 16> clip_from_world{};
    std::array<float, 4> light{};
    std::array<float, 4> right{};
    std::array<float, 4> up{};
    std::array<float, 4> forward{};
    std::array<float, 4> mode{};
};
constexpr std::size_t tile_stride = engine_gpu::uniform_offset_alignment;
static_assert(sizeof(TileData) <= tile_stride);
// Four cascades and six faces of two lamps.
constexpr std::size_t max_tiles = max_cascades + 12;

std::array<float, 4> vec4_of(coresdk_math::Vec3 v, float w) {
    return {v.x, v.y, v.z, w};
}

}  // namespace

std::pair<std::uint32_t, std::uint32_t> lamp_atlas_tiles(std::size_t lamps) {
    if (lamps == 0) {
        return {1, 1};
    }
    return lamps == 1 ? std::pair<std::uint32_t, std::uint32_t>{3, 2} : std::pair<std::uint32_t, std::uint32_t>{4, 3};
}

ShadowMaps::ShadowMaps(engine_gpu::GpuDevice& device, const std::vector<engine_gpu::VertexBufferLayout>& vertices,
                       const engine_gpu::VertexBufferLayout& skin, engine_gpu::BindGroupLayoutId material_layout,
                       engine_gpu::BindGroupLayoutId texture_layout, engine_gpu::BindGroupLayoutId joint_layout)
    : device_(device) {
    tiles_ = device.create_buffer(BufferUsage::Uniform, max_tiles * tile_stride);
    const engine_gpu::BindGroupLayoutId tile_layout =
        device.create_bind_group_layout({.bindings = {{.binding = 0,
                                                       .type = engine_gpu::BindingType::Uniform,
                                                       .dynamic_offset = true,
                                                       .size = sizeof(TileData)}}});
    const std::array<engine_gpu::BindGroupEntry, 1> entries{engine_gpu::BindGroupEntry{.binding = 0, .buffer = tiles_}};
    tile_group_ = device.create_bind_group(tile_layout, entries);
    constexpr std::array<CullMode, 3> culls{CullMode::Back, CullMode::None, CullMode::Front};
    std::vector<engine_gpu::VertexBufferLayout> skinned_vertices = vertices;
    skinned_vertices.push_back(skin);
    for (std::size_t cull = 0; cull < culls.size(); ++cull) {
        pipelines_.at(cull) = device.create_pipeline(
            {.shader = shadow_mesh_shader(),
             .vertex_buffers = vertices,
             .layouts = {tile_layout, material_layout, texture_layout},
             .depth = engine_gpu::DepthState{.format = shadow_map_format,
                                             .compare = engine_gpu::CompareFunction::GreaterEqual},
             .cull = culls.at(cull)});
        skinned_pipelines_.at(cull) = device.create_pipeline(
            {.shader = skinned_shadow_mesh_shader(),
             .vertex_buffers = skinned_vertices,
             .layouts = {tile_layout, material_layout, texture_layout, joint_layout},
             .depth = engine_gpu::DepthState{.format = shadow_map_format,
                                             .compare = engine_gpu::CompareFunction::GreaterEqual},
             .cull = culls.at(cull)});
    }
    fit(sun_, 1, 1);
    fit(lamp_, 1, 1);
}

void ShadowMaps::fit(Atlas& atlas, std::uint32_t width, std::uint32_t height) {
    if (atlas.id && atlas.width == width && atlas.height == height) {
        return;
    }
    if (atlas.id) {
        device_.destroy(atlas.id);
    }
    atlas = {.id = device_.create_texture(
                 {.width = width, .height = height, .format = shadow_map_format, .render_target = true}),
             .width = width,
             .height = height};
}

void ShadowMaps::render(std::span<const Cascade> cascades, std::span<const LampLight> lamps,
                        std::span<const Draw> casters) {
    const std::uint32_t sun_columns = cascades.size() > 1 ? 2 : 1;
    if (cascades.empty()) {
        fit(sun_, 1, 1);
    } else {
        fit(sun_, sun_columns * sun_tile_size, sun_columns * sun_tile_size);
    }
    const auto [columns, rows] = lamp_atlas_tiles(lamps.size());
    if (lamps.empty()) {
        fit(lamp_, 1, 1);
    } else {
        fit(lamp_, columns * lamp_tile_size, rows * lamp_tile_size);
    }

    struct Tile {
        engine_gpu::TextureId atlas{};
        engine_gpu::Rect viewport{};
        bool first = false;
    };
    std::vector<Tile> tiles;
    std::vector<std::byte> uniforms(max_tiles * tile_stride);
    const auto add = [&](const TileData& data, const Tile& tile) {
        std::memcpy(&uniforms[tiles.size() * tile_stride], &data, sizeof(data));
        tiles.push_back(tile);
    };
    for (std::uint32_t i = 0; i < cascades.size(); ++i) {
        add({.clip_from_world = cascades[i].clip_from_world}, {.atlas = sun_.id,
                                                               .viewport = {.x = (i % sun_columns) * sun_tile_size,
                                                                            .y = (i / sun_columns) * sun_tile_size,
                                                                            .width = sun_tile_size,
                                                                            .height = sun_tile_size},
                                                               .first = i == 0});
    }
    for (std::uint32_t lamp = 0; lamp < lamps.size(); ++lamp) {
        for (std::uint32_t face = 0; face < 6; ++face) {
            const CubeFace& axes = cube_faces().at(face);
            const std::uint32_t at = (lamp * 6) + face;
            add({.light = vec4_of(lamps[lamp].position, 0.0F),
                 .right = vec4_of(axes.right, 0.0F),
                 .up = vec4_of(axes.up, 0.0F),
                 .forward = vec4_of(axes.forward, lamps[lamp].near_plane),
                 .mode = {1.0F, 0.0F, 0.0F, 0.0F}},
                {.atlas = lamp_.id,
                 .viewport = {.x = (at % columns) * lamp_tile_size,
                              .y = (at / columns) * lamp_tile_size,
                              .width = lamp_tile_size,
                              .height = lamp_tile_size},
                 .first = at == 0});
        }
    }
    if (tiles.empty()) {
        return;
    }
    device_.write_buffer(tiles_, uniforms);
    std::vector<Draw> draws(casters.begin(), casters.end());
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        for (Draw& draw : draws) {
            draw.groups[0] = {.group = tile_group_, .dynamic_offset = static_cast<std::uint32_t>(i * tile_stride)};
        }
        device_.render({.depth = engine_gpu::DepthAttachment{.texture = tiles[i].atlas,
                                                             .load = tiles[i].first ? LoadOp::Clear : LoadOp::Load,
                                                             .clear = 0.0F},
                        .viewport = tiles[i].viewport},
                       draws);
    }
}

}  // namespace retreat::engine_render
