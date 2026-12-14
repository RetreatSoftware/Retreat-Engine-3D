#include "retreat_engine_render/mesh_scene.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "render_shaders_generated.hpp"
#include "shadows.hpp"
#include "tonemap_generated.hpp"

namespace retreat::engine_render {

using engine_assets::AlphaMode;
using engine_assets::Vertex;
using engine_gpu::BindGroupEntry;
using engine_gpu::BindingDesc;
using engine_gpu::BindingType;
using engine_gpu::BlendMode;
using engine_gpu::BufferUsage;
using engine_gpu::CullMode;
using engine_gpu::DepthState;
using engine_gpu::Draw;
using engine_gpu::PipelineDesc;
using engine_gpu::ShaderStages;
using engine_gpu::VertexBufferLayout;
using engine_gpu::VertexFormat;

namespace {

constexpr std::size_t max_suns = 4;
constexpr std::size_t max_lamps = 64;
constexpr std::size_t max_shadowed_lamps = 2;

// scene_mesh.wgsl's structures (vec4 and mat4 only, so the layouts agree).
struct SunData {
    glm::vec4 to_sun;
    glm::vec4 color;
    glm::vec4 bias;
};
struct CascadeData {
    glm::mat4 clip_from_world;
    glm::vec4 bounds;
};
struct LampData {
    glm::vec4 position;
    glm::vec4 color;
    glm::vec4 shadow;
};
struct FrameData {
    glm::mat4 view_proj;
    glm::vec4 view_z;
    glm::vec4 eye;
    glm::vec4 ambient;
    glm::vec4 counts;
    glm::vec4 atlas;
    std::array<SunData, max_suns> suns;
    std::array<CascadeData, max_cascades> cascades;
    std::array<LampData, max_lamps> lamps;
};
static_assert(sizeof(FrameData) <= engine_gpu::max_uniform_binding_size);
struct ObjectData {
    glm::mat4 model;
    glm::mat4 normal;
    glm::vec4 color;
    glm::vec4 emissive;
    glm::vec4 params;
    glm::vec4 flags;
};
constexpr std::size_t joint_bytes = sizeof(JointPalette::value_type);
// The shader's block is always the whole array, so that much of the buffer is bound from every palette's offset.
constexpr std::size_t palette_block = engine_assets::max_skin_joints * joint_bytes;
static_assert(palette_block <= engine_gpu::max_uniform_binding_size);
// engine_assets::SkinWeights as the GPU reads it.
struct SkinVertex {
    std::array<std::uint8_t, 4> joints;
    std::array<float, 4> weights;
};

constexpr std::size_t object_stride = engine_gpu::uniform_offset_alignment;
static_assert(sizeof(ObjectData) <= object_stride);

glm::vec3 to_glm(coresdk_math::Vec3 v) {
    return {v.x, v.y, v.z};
}

glm::mat4 to_glm(const engine_api::GlobalTransform& t) {
    const auto& m = t.linear;
    // glm takes columns.
    return {glm::vec4(m.row0.x, m.row1.x, m.row2.x, 0.0F), glm::vec4(m.row0.y, m.row1.y, m.row2.y, 0.0F),
            glm::vec4(m.row0.z, m.row1.z, m.row2.z, 0.0F),
            glm::vec4(t.translation.x, t.translation.y, t.translation.z, 1.0F)};
}

}  // namespace

JointPalette joint_palette(const engine_api::GlobalTransform& placed,
                           std::span<const engine_api::GlobalTransform> joints,
                           std::span<const std::array<float, 16>> inverse_bind) {
    const glm::mat4 root = to_glm(placed);
    // A flattened model (a zero scale) has no inverse and draws nothing anyway.
    const glm::mat4 to_root = glm::determinant(root) == 0.0F ? glm::mat4(0.0F) : glm::inverse(root);
    JointPalette out(std::min({joints.size(), inverse_bind.size(), engine_assets::max_skin_joints}));
    for (std::size_t i = 0; i < out.size(); ++i) {
        glm::mat4 bind{};
        std::memcpy(&bind, inverse_bind[i].data(), sizeof(bind));
        const glm::mat4 joint = to_root * to_glm(joints[i]) * bind;
        std::memcpy(out[i].data(), &joint, sizeof(joint));
    }
    return out;
}

MeshScene::MeshScene(engine_gpu::GpuDevice& device) : device_(device) {
    frame_uniform_ = device.create_buffer(BufferUsage::Uniform, sizeof(FrameData));
    frame_layout_ = device.create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Uniform, .size = sizeof(FrameData)},
                      {.binding = 1, .type = BindingType::DepthTexture, .stages = ShaderStages::Fragment},
                      {.binding = 2, .type = BindingType::DepthTexture, .stages = ShaderStages::Fragment},
                      {.binding = 3, .type = BindingType::ComparisonSampler, .stages = ShaderStages::Fragment},
                      {.binding = 4, .type = BindingType::Texture, .stages = ShaderStages::Fragment},
                      {.binding = 5, .type = BindingType::Sampler, .stages = ShaderStages::Fragment}}});
    object_layout_ = device.create_bind_group_layout(
        {.bindings = {
             {.binding = 0, .type = BindingType::Uniform, .dynamic_offset = true, .size = sizeof(ObjectData)}}});
    texture_layout_ = device.create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Texture, .stages = ShaderStages::Fragment},
                      {.binding = 1, .type = BindingType::Sampler, .stages = ShaderStages::Fragment},
                      {.binding = 2, .type = BindingType::Texture, .stages = ShaderStages::Fragment},
                      {.binding = 3, .type = BindingType::Sampler, .stages = ShaderStages::Fragment}}});
    joint_layout_ = device.create_bind_group_layout({.bindings = {{.binding = 0,
                                                                   .type = BindingType::Uniform,
                                                                   .stages = ShaderStages::Vertex,
                                                                   .dynamic_offset = true,
                                                                   .size = palette_block}}});
    shadow_sampler_ = device.create_sampler({.mip_filter = engine_gpu::Filter::Nearest,
                                             .address = engine_gpu::AddressMode::ClampToEdge,
                                             .compare = engine_gpu::CompareFunction::GreaterEqual});
    tonemap_sampler_ = device.create_sampler(
        {.mip_filter = engine_gpu::Filter::Nearest, .address = engine_gpu::AddressMode::ClampToEdge});
    tonemap_ = device.create_texture({.width = tonemap_columns * tonemap_size,
                                      .height = tonemap_rows * tonemap_size,
                                      .format = engine_gpu::TextureFormat::Rgba8UnormSrgb});
    device.write_texture(tonemap_, 0, tonemap_atlas);

    white_ = device.create_texture(
        {.width = 1, .height = 1, .format = engine_gpu::TextureFormat::Rgba8UnormSrgb, .mip_levels = 1});
    constexpr std::array<std::uint8_t, 4> white{255, 255, 255, 255};
    device.write_texture(white_, 0, white);

    const VertexBufferLayout vertices{
        .stride = sizeof(Vertex),
        .attributes = {{.location = 0, .format = VertexFormat::Float32x3, .offset = offsetof(Vertex, position)},
                       {.location = 1, .format = VertexFormat::Float32x3, .offset = offsetof(Vertex, normal)},
                       {.location = 2, .format = VertexFormat::Float32x2, .offset = offsetof(Vertex, uv)},
                       {.location = 3, .format = VertexFormat::Float32x4, .offset = offsetof(Vertex, color)}}};
    const VertexBufferLayout skin{
        .stride = sizeof(SkinVertex),
        .attributes = {{.location = 4, .format = VertexFormat::Uint8x4, .offset = offsetof(SkinVertex, joints)},
                       {.location = 5, .format = VertexFormat::Float32x4, .offset = offsetof(SkinVertex, weights)}}};
    constexpr std::array<CullMode, 3> culls{CullMode::Back, CullMode::None, CullMode::Front};
    for (std::size_t blended = 0; blended < 2; ++blended) {
        for (std::size_t cull = 0; cull < culls.size(); ++cull) {
            pipelines_.at(blended).at(cull) =
                device.create_pipeline({.shader = scene_mesh_shader(),
                                        .vertex_buffers = {vertices},
                                        .layouts = {frame_layout_, object_layout_, texture_layout_},
                                        .color_formats = {scene_color_format},
                                        .depth = DepthState{.format = scene_depth_format, .write = blended == 0},
                                        .blend = blended == 0 ? BlendMode::Opaque : BlendMode::Alpha,
                                        .cull = culls.at(cull),
                                        .samples = scene_samples});
            skinned_pipelines_.at(blended).at(cull) =
                device.create_pipeline({.shader = skinned_mesh_shader(),
                                        .vertex_buffers = {vertices, skin},
                                        .layouts = {frame_layout_, object_layout_, texture_layout_, joint_layout_},
                                        .color_formats = {scene_color_format},
                                        .depth = DepthState{.format = scene_depth_format, .write = blended == 0},
                                        .blend = blended == 0 ? BlendMode::Opaque : BlendMode::Alpha,
                                        .cull = culls.at(cull),
                                        .samples = scene_samples});
        }
    }
    shadows_ = std::make_unique<ShadowMaps>(device, vertices, skin, object_layout_, texture_layout_, joint_layout_);
}

MeshScene::~MeshScene() = default;

// The frame's bind group holds the shadow atlases, which are remade when what casts shadows changes.
void MeshScene::bind_frame(engine_gpu::TextureId sun_atlas, engine_gpu::TextureId lamp_atlas) {
    if (frame_group_ && sun_atlas == bound_sun_atlas_ && lamp_atlas == bound_lamp_atlas_) {
        return;
    }
    // A new atlas means the old one was destroyed, which invalidated the old group.
    const std::array<BindGroupEntry, 6> entries{BindGroupEntry{.binding = 0, .buffer = frame_uniform_},
                                                BindGroupEntry{.binding = 1, .texture = sun_atlas},
                                                BindGroupEntry{.binding = 2, .texture = lamp_atlas},
                                                BindGroupEntry{.binding = 3, .sampler = shadow_sampler_},
                                                BindGroupEntry{.binding = 4, .texture = tonemap_},
                                                BindGroupEntry{.binding = 5, .sampler = tonemap_sampler_}};
    frame_group_ = device_.create_bind_group(frame_layout_, entries);
    bound_sun_atlas_ = sun_atlas;
    bound_lamp_atlas_ = lamp_atlas;
}

// Frees the GPU copies of assets nobody holds any more.
void MeshScene::release_dead() {
    std::erase_if(meshes_, [this](const auto& entry) {
        if (!entry.second.owner.expired()) {
            return false;
        }
        device_.destroy(entry.second.vertices);
        device_.destroy(entry.second.indices);
        if (entry.second.skin) {
            device_.destroy(entry.second.skin);
        }
        return true;
    });
    std::erase_if(textures_, [this](const auto& entry) {
        if (!entry.second.owner.expired()) {
            return false;
        }
        const engine_gpu::TextureId gone = entry.second.id;
        std::erase_if(groups_, [this, gone](const auto& group) {
            if (group.second.base != gone && group.second.emissive != gone) {
                return false;
            }
            device_.destroy(group.second.id);
            return true;
        });
        device_.destroy(gone);
        return true;
    });
}

const MeshScene::Mesh& MeshScene::mesh_of(const std::shared_ptr<const engine_assets::MeshAsset>& asset) {
    if (const auto found = meshes_.find(asset->id); found != meshes_.end()) {
        return found->second;
    }
    Mesh mesh{.owner = asset,
              .vertices = device_.create_buffer(BufferUsage::Vertex, std::as_bytes(std::span(asset->vertices))),
              .indices = device_.create_buffer(BufferUsage::Index, std::as_bytes(std::span(asset->indices))),
              .index_count = static_cast<std::uint32_t>(asset->indices.size())};
    if (!asset->skin.empty() && asset->skin.size() == asset->vertices.size()) {
        std::vector<SkinVertex> skin(asset->skin.size());
        for (std::size_t i = 0; i < skin.size(); ++i) {
            for (std::size_t k = 0; k < 4; ++k) {
                skin[i].joints.at(k) = static_cast<std::uint8_t>(asset->skin[i].joints.at(k));
            }
            skin[i].weights = asset->skin[i].weights;
        }
        mesh.skin = device_.create_buffer(BufferUsage::Vertex, std::as_bytes(std::span(skin)));
    }
    if (!asset->vertices.empty()) {
        glm::vec3 low(asset->vertices.front().position[0], asset->vertices.front().position[1],
                      asset->vertices.front().position[2]);
        glm::vec3 high = low;
        for (const Vertex& v : asset->vertices) {
            const glm::vec3 at(v.position[0], v.position[1], v.position[2]);
            low = glm::min(low, at);
            high = glm::max(high, at);
        }
        const glm::vec3 center = (low + high) * 0.5F;
        mesh.center = {center.x, center.y, center.z};
    }
    return meshes_.emplace(asset->id, std::move(mesh)).first->second;
}

// White while the texture is loading, when it failed, and when there is none.
engine_gpu::TextureId MeshScene::texture_of(const engine_assets::TextureRef& ref) {
    if (ref.texture == nullptr) {
        return white_;
    }
    engine_assets::TextureAsset& asset = *ref.texture;
    const auto found = textures_.find(asset.id);
    if (found != textures_.end() && found->second.version == asset.version) {
        return found->second.id;
    }
    if (asset.levels.empty()) {
        return found != textures_.end() ? found->second.id : white_;
    }
    const engine_gpu::TextureId id =
        device_.create_texture({.width = asset.levels.front().width,
                                .height = asset.levels.front().height,
                                .format = engine_gpu::TextureFormat::Rgba8UnormSrgb,
                                .mip_levels = static_cast<std::uint32_t>(asset.levels.size())});
    for (std::size_t level = 0; level < asset.levels.size(); ++level) {
        device_.write_texture(id, static_cast<std::uint32_t>(level), asset.levels[level].rgba);
    }
    // The pixels live on the GPU from here; a changed file brings new ones and a new version.
    asset.levels = {};
    if (found != textures_.end()) {
        std::erase_if(groups_, [this, old = found->second.id](const auto& group) {
            if (group.second.base != old && group.second.emissive != old) {
                return false;
            }
            device_.destroy(group.second.id);
            return true;
        });
        device_.destroy(found->second.id);
        textures_.erase(found);
    }
    textures_.emplace(asset.id, Texture{.owner = ref.texture, .id = id, .version = asset.version});
    return id;
}

std::uint32_t MeshScene::sampler_of(const engine_assets::SamplerSpec& spec) {
    const auto found = std::ranges::find(sampler_specs_, spec);
    if (found != sampler_specs_.end()) {
        return static_cast<std::uint32_t>(found - sampler_specs_.begin());
    }
    const bool linear = spec.filter == engine_gpu::Filter::Linear && spec.mip_filter == engine_gpu::Filter::Linear;
    sampler_specs_.push_back(spec);
    samplers_.push_back(device_.create_sampler({.filter = spec.filter,
                                                .mip_filter = spec.mip_filter,
                                                .address = spec.address_u,
                                                .address_v = spec.address_v,
                                                .max_anisotropy = static_cast<std::uint16_t>(linear ? 8 : 1)}));
    return static_cast<std::uint32_t>(samplers_.size() - 1);
}

engine_gpu::BindGroupId MeshScene::group_of(const engine_assets::MaterialAsset& material) {
    const engine_gpu::TextureId base = texture_of(material.base_texture);
    const engine_gpu::TextureId emissive = texture_of(material.emissive_texture);
    const GroupKey key{.base = base.index,
                       .base_sampler = sampler_of(material.base_texture.sampler),
                       .emissive = emissive.index,
                       .emissive_sampler = sampler_of(material.emissive_texture.sampler)};
    if (const auto found = groups_.find(key);
        found != groups_.end() && found->second.base == base && found->second.emissive == emissive) {
        return found->second.id;
    }
    const std::array<BindGroupEntry, 4> entries{
        BindGroupEntry{.binding = 0, .texture = base},
        BindGroupEntry{.binding = 1, .sampler = samplers_[key.base_sampler]},
        BindGroupEntry{.binding = 2, .texture = emissive},
        BindGroupEntry{.binding = 3, .sampler = samplers_[key.emissive_sampler]}};
    const engine_gpu::BindGroupId id = device_.create_bind_group(texture_layout_, entries);
    groups_.insert_or_assign(key, Group{.id = id, .base = base, .emissive = emissive});
    return id;
}

void MeshScene::reserve_objects(std::size_t count) {
    if (count <= object_capacity_) {
        return;
    }
    if (object_group_) {
        device_.destroy(object_group_);
        device_.destroy(object_uniforms_);
    }
    object_capacity_ = std::max({count, object_capacity_ * 2, std::size_t{64}});
    object_uniforms_ = device_.create_buffer(BufferUsage::Uniform, object_capacity_ * object_stride);
    const std::array<BindGroupEntry, 1> entries{BindGroupEntry{.binding = 0, .buffer = object_uniforms_}};
    object_group_ = device_.create_bind_group(object_layout_, entries);
}

std::map<const JointPalette*, std::uint32_t> MeshScene::write_palettes(std::span<const SceneItem> items) {
    std::map<const JointPalette*, std::uint32_t> offsets;
    std::vector<std::byte> bytes;
    for (const SceneItem& item : items) {
        const JointPalette* palette = item.joints.get();
        if (palette == nullptr || palette->empty() || offsets.contains(palette)) {
            continue;
        }
        const std::size_t at = bytes.size();
        const std::size_t size = palette->size() * joint_bytes;
        offsets.emplace(palette, static_cast<std::uint32_t>(at));
        bytes.resize(at + ((size + object_stride - 1) / object_stride) * object_stride);
        std::memcpy(&bytes[at], palette->data(), size);
    }
    if (bytes.empty()) {
        return offsets;
    }
    // The last palette's block must still lie inside the buffer.
    const std::size_t needed = bytes.size() + palette_block;
    if (needed > joint_capacity_) {
        if (joint_group_) {
            device_.destroy(joint_group_);
            device_.destroy(joint_uniforms_);
        }
        joint_capacity_ = std::max(needed, joint_capacity_ * 2);
        joint_uniforms_ = device_.create_buffer(BufferUsage::Uniform, joint_capacity_);
        const std::array<BindGroupEntry, 1> entries{BindGroupEntry{.binding = 0, .buffer = joint_uniforms_}};
        joint_group_ = device_.create_bind_group(joint_layout_, entries);
    }
    device_.write_buffer(joint_uniforms_, bytes);
    return offsets;
}

void MeshScene::add_to(Renderer& renderer, const SceneCamera& camera, const SceneLights& lights,
                       std::span<const SceneItem> items) {
    release_dead();
    if (items.empty()) {
        return;
    }
    const float aspect = static_cast<float>(renderer.width()) / static_cast<float>(renderer.height());
    const glm::mat4 projection =
        glm::perspectiveRH_ZO(glm::radians(camera.fov_y_degrees), aspect, camera.near_plane, camera.far_plane);
    const glm::mat4 view = glm::lookAtRH(to_glm(camera.eye), to_glm(camera.target), to_glm(camera.up));
    FrameData frame{};
    frame.view_proj = projection * view;
    frame.view_z = {view[0][2], view[1][2], view[2][2], view[3][2]};
    frame.eye = glm::vec4(to_glm(camera.eye), 1.0F);
    frame.ambient = glm::vec4(to_glm(lights.ambient), 0.0F);

    // Suns: the first one with shadows gets the cascades. WebGL2 draws one cascade (as Bevy does there).
    const std::size_t sun_count = std::min(lights.suns.size(), max_suns);
    std::vector<Cascade> cascades;
    for (std::size_t i = 0; i < sun_count; ++i) {
        const SunLight& sun = lights.suns[i];
        const bool shadowed = sun.shadows && cascades.empty();
        if (shadowed) {
            const bool webgl2 = device_.backend() == engine_gpu::BackendKind::WebGl2;
            cascades = sun_cascades(camera, aspect, sun.to_sun, webgl2 ? 1 : max_cascades, sun_tile_size);
        }
        frame.suns.at(i) = {.to_sun = glm::vec4(to_glm(sun.to_sun), shadowed ? 1.0F : 0.0F),
                            .color = glm::vec4(to_glm(sun.color), 0.0F),
                            .bias = {sun.depth_bias, sun.normal_bias, 0.0F, 0.0F}};
    }
    const std::uint32_t sun_columns = cascades.size() > 1 ? 2 : 1;
    for (std::size_t i = 0; i < cascades.size(); ++i) {
        CascadeData& data = frame.cascades.at(i);
        std::memcpy(&data.clip_from_world, cascades[i].clip_from_world.data(), sizeof(data.clip_from_world));
        const std::size_t column = i % sun_columns;
        const std::size_t row = i / sun_columns;
        data.bounds = {cascades[i].far_bound, cascades[i].texel_size, static_cast<float>(column),
                       static_cast<float>(row)};
    }

    // Lamps: the nearest ones in view; the nearest two with shadows cast them.
    std::vector<LampLight> shadowed;
    const std::vector<std::size_t> picked = pick_lamps(camera, aspect, lights.lamps, max_lamps);
    for (std::size_t i = 0; i < picked.size(); ++i) {
        const LampLight& lamp = lights.lamps[picked[i]];
        float slot = -1.0F;
        if (lamp.shadows && shadowed.size() < max_shadowed_lamps) {
            slot = static_cast<float>(shadowed.size());
            shadowed.push_back(lamp);
        }
        frame.lamps.at(i) = {
            .position = glm::vec4(to_glm(lamp.position), 1.0F / std::max(lamp.range * lamp.range, 0.0001F)),
            .color = glm::vec4(to_glm(lamp.color), lamp.radius),
            .shadow = {slot, lamp.depth_bias, lamp.normal_bias, lamp.near_plane}};
    }
    frame.counts = {static_cast<float>(sun_count), static_cast<float>(picked.size()),
                    static_cast<float>(cascades.size()), exposure_of(camera_ev100)};
    const auto [lamp_columns, lamp_rows] = lamp_atlas_tiles(shadowed.size());
    frame.atlas = {static_cast<float>(sun_columns), static_cast<float>(lamp_columns), static_cast<float>(lamp_rows),
                   0.0F};
    device_.write_buffer(frame_uniform_, std::as_bytes(std::span<const FrameData, 1>(&frame, 1)));
    reserve_objects(items.size());
    const std::map<const JointPalette*, std::uint32_t> palettes = write_palettes(items);

    std::vector<std::byte> objects(items.size() * object_stride);
    std::vector<Draw> blended_draws;
    std::vector<Draw> casters;
    std::vector<Draw> opaque_draws;
    std::vector<std::pair<float, std::size_t>> blended;  // squared distance, index into blended_draws
    for (std::size_t i = 0; i < items.size(); ++i) {
        const SceneItem& item = items[i];
        if (item.mesh == nullptr || item.material == nullptr || item.mesh->indices.empty()) {
            continue;
        }
        const engine_assets::MaterialAsset& material = *item.material;
        const Mesh& mesh = mesh_of(item.mesh);
        const glm::mat4 model = to_glm(item.transform);
        const bool blend = material.alpha_mode == AlphaMode::Blend;
        const bool mirrored = glm::determinant(glm::mat3(model)) < 0.0F;
        const bool flat = glm::determinant(glm::mat3(model)) == 0.0F;
        const ObjectData data{
            .model = model,
            .normal = flat ? model : glm::mat4(glm::inverseTranspose(glm::mat3(model))),
            .color = {material.base_color[0], material.base_color[1], material.base_color[2], material.base_color[3]},
            .emissive = {material.emissive[0], material.emissive[1], material.emissive[2], mirrored ? 1.0F : 0.0F},
            .params = {material.metallic, material.roughness,
                       material.alpha_mode == AlphaMode::Mask ? material.alpha_cutoff : -1.0F, blend ? 1.0F : 0.0F},
            .flags = {item.receives_shadow ? 1.0F : 0.0F, 0.0F, 0.0F, 0.0F}};
        const auto offset = static_cast<std::uint32_t>(i * object_stride);
        std::memcpy(&objects[offset], &data, sizeof(data));
        const std::size_t cull = material.double_sided ? 1 : (mirrored ? 2 : 0);
        const auto palette = mesh.skin ? palettes.find(item.joints.get()) : palettes.end();
        const bool skinned = palette != palettes.end();
        Draw draw{.pipeline = (skinned ? skinned_pipelines_ : pipelines_).at(blend ? 1 : 0).at(cull),
                  .groups = {{{}, {.group = object_group_, .dynamic_offset = offset}, {.group = group_of(material)}}},
                  .vertex_buffers = {{{.buffer = mesh.vertices}}},
                  .index_buffer = mesh.indices,
                  .count = mesh.index_count};
        if (skinned) {
            draw.groups[3] = {.group = joint_group_, .dynamic_offset = palette->second};
            draw.vertex_buffers[1] = {.buffer = mesh.skin};
        }
        if (item.casts_shadow) {
            Draw caster = draw;
            caster.pipeline = shadows_->pipeline(cull, skinned);
            casters.push_back(caster);
        }
        if (!blend) {
            opaque_draws.push_back(draw);
            continue;
        }
        const glm::vec3 to_eye = glm::vec3(model * glm::vec4(to_glm(mesh.center), 1.0F)) - to_glm(camera.eye);
        blended.emplace_back(glm::dot(to_eye, to_eye), blended_draws.size());
        blended_draws.push_back(draw);
    }
    device_.write_buffer(object_uniforms_, objects);
    // The shadow passes run now, before the frame's passes sample the atlases.
    shadows_->render(cascades, shadowed, casters);
    bind_frame(shadows_->sun_atlas(), shadows_->lamp_atlas());
    const auto add = [this, &renderer](Draw draw) {
        draw.groups[0] = {.group = frame_group_};
        renderer.add_draw(main_pass, draw);
    };
    std::ranges::for_each(opaque_draws, add);
    std::ranges::stable_sort(blended, [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [distance, index] : blended) {
        add(blended_draws[index]);
    }
}

}  // namespace retreat::engine_render
