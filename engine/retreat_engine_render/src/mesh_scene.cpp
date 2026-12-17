#include "retreat_engine_render/mesh_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <set>
#include <string_view>

#include "material_shader_generated.hpp"
#include "render_shaders_generated.hpp"
#include "retreat_engine_render/culling.hpp"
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
    glm::vec4 time;
    glm::vec4 fog_color;  // linear; w: alpha (0: no fog)
    glm::vec4 look;       // fog start, fog end, exposure scale, post saturation
    std::array<SunData, max_suns> suns;
    std::array<CascadeData, max_cascades> cascades;
    std::array<LampData, max_lamps> lamps;
};
static_assert(sizeof(FrameData) <= engine_gpu::max_uniform_binding_size);
// The shaders' Material block: one slot per material.
struct MaterialData {
    glm::vec4 color;
    glm::vec4 emissive;
    glm::vec4 params;
};
constexpr std::size_t material_stride = engine_gpu::uniform_offset_alignment;
static_assert(sizeof(MaterialData) <= material_stride);
// The shaders' per-instance attributes (locations 4 to 11).
struct InstanceData {
    glm::mat4 model;
    std::array<glm::vec4, 3> normal;
    glm::vec4 flags;  // receives shadows, mirrored
};
static_assert(sizeof(InstanceData) == 128);
constexpr std::size_t joint_bytes = sizeof(JointPalette::value_type);
// The shader's block is always the whole array, so that much of the buffer is bound from every palette's offset.
constexpr std::size_t palette_block = engine_assets::max_skin_joints * joint_bytes;
static_assert(palette_block <= engine_gpu::max_uniform_binding_size);
// engine_assets::SkinWeights as the GPU reads it.
struct SkinVertex {
    std::array<std::uint8_t, 4> joints;
    std::array<float, 4> weights;
};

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

glm::mat4 projection_of(const Renderer& renderer, const SceneCamera& camera) {
    const float aspect = static_cast<float>(renderer.width()) / static_cast<float>(renderer.height());
    return glm::perspectiveRH_ZO(glm::radians(camera.fov_y_degrees), aspect, camera.near_plane, camera.far_plane);
}

glm::mat4 view_of(const SceneCamera& camera) {
    return glm::lookAtRH(to_glm(camera.eye), to_glm(camera.target), to_glm(camera.up));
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
    material_layout_ = device.create_bind_group_layout(
        {.bindings = {
             {.binding = 0, .type = BindingType::Uniform, .dynamic_offset = true, .size = sizeof(MaterialData)}}});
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

    const VertexBufferLayout& vertices = vertex_layout_ = {
        .stride = sizeof(Vertex),
        .attributes = {{.location = 0, .format = VertexFormat::Float32x3, .offset = offsetof(Vertex, position)},
                       {.location = 1, .format = VertexFormat::Float32x3, .offset = offsetof(Vertex, normal)},
                       {.location = 2, .format = VertexFormat::Float32x2, .offset = offsetof(Vertex, uv)},
                       {.location = 3, .format = VertexFormat::Float32x4, .offset = offsetof(Vertex, color)}}};
    VertexBufferLayout instances{.stride = sizeof(InstanceData), .per_instance = true};
    for (std::uint32_t i = 0; i < 8; ++i) {
        instances.attributes.push_back({.location = 4 + i,
                                        .format = VertexFormat::Float32x4,
                                        .offset = i * static_cast<std::uint32_t>(sizeof(glm::vec4))});
    }
    instance_layout_ = instances;
    const VertexBufferLayout& skin = skin_layout_ = {
        .stride = sizeof(SkinVertex),
        .attributes = {{.location = 12, .format = VertexFormat::Uint8x4, .offset = offsetof(SkinVertex, joints)},
                       {.location = 13, .format = VertexFormat::Float32x4, .offset = offsetof(SkinVertex, weights)}}};
    constexpr std::array<CullMode, 3> culls{CullMode::Back, CullMode::None, CullMode::Front};
    for (std::size_t blended = 0; blended < 2; ++blended) {
        for (std::size_t cull = 0; cull < culls.size(); ++cull) {
            pipelines_.at(blended).at(cull) =
                device.create_pipeline({.shader = scene_mesh_shader(),
                                        .vertex_buffers = {vertices, instances},
                                        .layouts = {frame_layout_, material_layout_, texture_layout_},
                                        .color_formats = {scene_color_format},
                                        .depth = DepthState{.format = scene_depth_format, .write = blended == 0},
                                        .blend = blended == 0 ? BlendMode::Opaque : BlendMode::Alpha,
                                        .cull = culls.at(cull),
                                        .samples = scene_samples});
            skinned_pipelines_.at(blended).at(cull) =
                device.create_pipeline({.shader = skinned_mesh_shader(),
                                        .vertex_buffers = {vertices, instances, skin},
                                        .layouts = {frame_layout_, material_layout_, texture_layout_, joint_layout_},
                                        .color_formats = {scene_color_format},
                                        .depth = DepthState{.format = scene_depth_format, .write = blended == 0},
                                        .blend = blended == 0 ? BlendMode::Opaque : BlendMode::Alpha,
                                        .cull = culls.at(cull),
                                        .samples = scene_samples});
        }
    }
    shadows_ = std::make_unique<ShadowMaps>(device, std::vector{vertices, instances}, skin, material_layout_,
                                            texture_layout_, joint_layout_);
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
    std::erase_if(materials_, [this](const auto& entry) {
        if (!entry.second.owner.expired()) {
            return false;
        }
        free_material_slots_.push_back(entry.second.slot);
        return true;
    });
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
        float farthest = 0.0F;
        for (const Vertex& v : asset->vertices) {
            const glm::vec3 away = glm::vec3(v.position[0], v.position[1], v.position[2]) - center;
            farthest = std::max(farthest, glm::dot(away, away));
        }
        mesh.radius = std::sqrt(farthest);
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
    samplers_.push_back(
        device_.create_sampler({.filter = spec.filter,
                                .mip_filter = spec.mip_filter,
                                .address = spec.address_u,
                                .address_v = spec.address_v,
                                .max_anisotropy = static_cast<std::uint16_t>(linear ? spec.anisotropy : 1)}));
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

std::uint32_t MeshScene::material_offset(const std::shared_ptr<const engine_assets::MaterialAsset>& asset) {
    if (const auto found = materials_.find(asset->id); found != materials_.end()) {
        return static_cast<std::uint32_t>(found->second.slot * material_stride);
    }
    const bool blend = asset->alpha_mode == AlphaMode::Blend;
    const MaterialData data{
        .color = {asset->base_color[0], asset->base_color[1], asset->base_color[2], asset->base_color[3]},
        .emissive = {asset->emissive[0], asset->emissive[1], asset->emissive[2], asset->unlit ? 1.0F : 0.0F},
        .params = {asset->metallic, asset->roughness,
                   asset->alpha_mode == AlphaMode::Mask ? asset->alpha_cutoff : -1.0F, blend ? 1.0F : 0.0F}};
    std::uint32_t slot = 0;
    if (!free_material_slots_.empty()) {
        slot = free_material_slots_.back();
        free_material_slots_.pop_back();
    } else {
        slot = static_cast<std::uint32_t>(materials_.size());
    }
    const std::size_t offset = slot * material_stride;
    if (offset + material_stride > material_bytes_.size()) {
        // A bigger buffer, with every slot written so far.
        material_bytes_.resize(std::max({offset + material_stride, material_bytes_.size() * 2, 64 * material_stride}));
        if (material_group_) {
            device_.destroy(material_group_);
            device_.destroy(material_uniforms_);
        }
        material_uniforms_ = device_.create_buffer(BufferUsage::Uniform, material_bytes_.size());
        const std::array<BindGroupEntry, 1> entries{BindGroupEntry{.binding = 0, .buffer = material_uniforms_}};
        material_group_ = device_.create_bind_group(material_layout_, entries);
        std::memcpy(&material_bytes_[offset], &data, sizeof(data));
        device_.write_buffer(material_uniforms_, material_bytes_);
    } else {
        std::memcpy(&material_bytes_[offset], &data, sizeof(data));
        device_.write_buffer(material_uniforms_, std::span(material_bytes_).subspan(offset, material_stride), offset);
    }
    materials_.emplace(asset->id, Material{.owner = asset, .slot = slot});
    return static_cast<std::uint32_t>(offset);
}

void MeshScene::reserve_instances(std::size_t count) {
    if (count <= instance_capacity_) {
        return;
    }
    if (instances_) {
        device_.destroy(instances_);
    }
    instance_capacity_ = std::max({count, instance_capacity_ * 2, std::size_t{64}});
    instances_ = device_.create_buffer(BufferUsage::Vertex, instance_capacity_ * sizeof(InstanceData));
}

std::size_t MeshScene::count_visible(const Renderer& renderer, const SceneCamera& camera,
                                     std::span<const SceneItem> items) {
    release_dead();
    const Frustum frustum = frustum_of(projection_of(renderer, camera) * view_of(camera));
    return static_cast<std::size_t>(std::ranges::count_if(items, [this, &frustum](const SceneItem& item) {
        if (item.mesh == nullptr || item.material == nullptr || item.mesh->indices.empty()) {
            return false;
        }
        const Mesh& mesh = mesh_of(item.mesh);
        const glm::mat4 model = to_glm(item.transform);
        if (mesh.skin && item.joints != nullptr) {
            return true;  // posed meshes are never culled
        }
        return sphere_in_frustum(frustum, glm::vec3(model * glm::vec4(to_glm(mesh.center), 1.0F)),
                                 transformed_radius(model, mesh.radius));
    }));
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
        bytes.resize(at + ((size + engine_gpu::uniform_offset_alignment - 1) / engine_gpu::uniform_offset_alignment) *
                              engine_gpu::uniform_offset_alignment);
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
                       std::span<const SceneItem> items, float seconds) {
    release_dead();
    stats_ = {};
    if (items.empty()) {
        return;
    }
    const float aspect = static_cast<float>(renderer.width()) / static_cast<float>(renderer.height());
    const glm::mat4 projection = projection_of(renderer, camera);
    const glm::mat4 view = view_of(camera);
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
    frame.time = {seconds, 0.0F, 0.0F, 0.0F};
    frame.fog_color = glm::vec4(to_glm(camera.fog_color), camera.fog_alpha);
    frame.look = {camera.fog_start, camera.fog_end, grading_exposure_scale(camera.grading_exposure),
                  camera.post_saturation};
    device_.write_buffer(frame_uniform_, std::as_bytes(std::span<const FrameData, 1>(&frame, 1)));
    const std::map<const JointPalette*, std::uint32_t> palettes = write_palettes(items);

    // Before the draws: taking over rebuilt pipelines destroys the old ones, which no draw may point at.
    std::set<std::string_view> used;
    for (const SceneItem& item : items) {
        if (const auto found = shaders_.find(item.shader); found != shaders_.end() && used.insert(item.shader).second) {
            advance(found->second);
        }
    }

    // One batch is one draw call: every item in it shares the mesh, the material and the pipeline.
    struct Batch {
        Draw draw{};
        std::vector<InstanceData> instances{};
    };
    struct Batches {
        std::vector<Batch> list{};                                     // in the order of their first item
        std::map<std::array<std::uint64_t, 4>, std::size_t> by_key{};  // lookup only

        Batch& at(const std::array<std::uint64_t, 4>& key, const Draw& draw) {
            const auto [found, added] = by_key.try_emplace(key, list.size());
            if (added) {
                list.push_back({.draw = draw});
            }
            return list[found->second];
        }
    };
    Batches opaque;
    Batches casting;
    std::vector<Batch> blended_batches;
    std::vector<std::pair<float, std::size_t>> blended;  // squared distance, index into blended_batches
    const Frustum frustum = frustum_of(frame.view_proj);
    for (const SceneItem& item : items) {
        if (item.mesh == nullptr || item.material == nullptr || item.mesh->indices.empty()) {
            continue;
        }
        const engine_assets::MaterialAsset& material = *item.material;
        const Mesh& mesh = mesh_of(item.mesh);
        const glm::mat4 model = to_glm(item.transform);
        const glm::vec3 center = glm::vec3(model * glm::vec4(to_glm(mesh.center), 1.0F));
        const auto palette = mesh.skin ? palettes.find(item.joints.get()) : palettes.end();
        const bool skinned = palette != palettes.end();
        // A posed mesh is never culled: its bounds are those of the bind pose.
        const bool visible = skinned || sphere_in_frustum(frustum, center, transformed_radius(model, mesh.radius));
        if (!visible && !item.casts_shadow) {
            continue;
        }
        const bool blend = material.alpha_mode == AlphaMode::Blend;
        const float determinant = glm::determinant(glm::mat3(model));
        const bool mirrored = determinant < 0.0F;
        const glm::mat3 normal = determinant == 0.0F ? glm::mat3(model) : glm::inverseTranspose(glm::mat3(model));
        const InstanceData instance{
            .model = model,
            .normal = {glm::vec4(normal[0], 0.0F), glm::vec4(normal[1], 0.0F), glm::vec4(normal[2], 0.0F)},
            .flags = {item.receives_shadow ? 1.0F : 0.0F, mirrored ? 1.0F : 0.0F, 0.0F, 0.0F}};
        const std::size_t cull = material.double_sided ? 1 : (mirrored ? 2 : 0);
        const std::uint32_t material_at = material_offset(item.material);
        // The buffers of the material and the instances are set below: they may grow while items are visited.
        Draw draw{.pipeline = (skinned ? skinned_pipelines_ : pipelines_).at(blend ? 1 : 0).at(cull),
                  .groups = {{{}, {.dynamic_offset = material_at}, {.group = group_of(material)}}},
                  .vertex_buffers = {{{.buffer = mesh.vertices}}},
                  .index_buffer = mesh.indices,
                  .count = mesh.index_count};
        // Items of one skin share a palette and so may share a draw; 0 is "not skinned".
        std::uint64_t pose = 0;
        if (skinned) {
            draw.groups[3] = {.group = joint_group_, .dynamic_offset = palette->second};
            draw.vertex_buffers[2] = {.buffer = mesh.skin};
            pose = std::uint64_t{palette->second} + 1;
        }
        if (item.casts_shadow) {
            // Opaque casters only need the depth, whatever their material; cut-out ones need their own texture.
            const bool cut_out = material.alpha_mode != AlphaMode::Opaque;
            Draw caster = draw;
            caster.pipeline = shadows_->pipeline(cull, skinned);
            casting.at({cull, item.mesh->id, cut_out ? material.id : 0, pose}, caster).instances.push_back(instance);
            ++stats_.casters;
        }
        if (!visible) {
            continue;
        }
        // A material shader replaces the look once compiled (opaque only); the shadow stays that of the mesh.
        if (const auto found = shaders_.find(item.shader); !item.shader.empty() && found != shaders_.end()) {
            const Shader& shader = found->second;
            if (shader.ready) {
                Draw custom = draw;
                custom.pipeline = shader.ready->at(skinned ? cull + 3 : cull);
                custom.groups[2] = {.group = shader.group};
                const auto number = static_cast<std::uint64_t>(std::distance(shaders_.begin(), found)) + 1;
                opaque.at({cull + (number * 8), item.mesh->id, material.id, pose}, custom)
                    .instances.push_back(instance);
                ++stats_.visible;
                continue;
            }
        }
        ++stats_.visible;
        if (!blend) {
            opaque.at({cull, item.mesh->id, material.id, pose}, draw).instances.push_back(instance);
            continue;
        }
        const glm::vec3 to_eye = center - to_glm(camera.eye);
        blended.emplace_back(glm::dot(to_eye, to_eye), blended_batches.size());
        blended_batches.push_back({.draw = draw, .instances = {instance}});
    }

    std::vector<InstanceData> all;
    const auto place = [this, &all](std::vector<Batch>& batches) {
        for (Batch& batch : batches) {
            batch.draw.groups[1].group = material_group_;
            batch.draw.vertex_buffers[1] = {.offset = static_cast<std::uint32_t>(all.size() * sizeof(InstanceData))};
            batch.draw.instance_count = static_cast<std::uint32_t>(batch.instances.size());
            all.insert(all.end(), batch.instances.begin(), batch.instances.end());
        }
    };
    place(opaque.list);
    place(blended_batches);
    place(casting.list);
    reserve_instances(all.size());
    if (!all.empty()) {
        device_.write_buffer(instances_, std::as_bytes(std::span(all)));
    }
    std::vector<Draw> casters;
    casters.reserve(casting.list.size());
    for (Batch& batch : casting.list) {
        batch.draw.vertex_buffers[1].buffer = instances_;
        casters.push_back(batch.draw);
    }
    stats_.caster_draws = casters.size();
    stats_.draws = opaque.list.size() + blended_batches.size();
    // The shadow passes run now, before the frame's passes sample the atlases.
    shadows_->render(cascades, shadowed, casters);
    bind_frame(shadows_->sun_atlas(), shadows_->lamp_atlas());
    const auto add = [this, &renderer](Draw draw) {
        draw.groups[0] = {.group = frame_group_};
        draw.vertex_buffers[1].buffer = instances_;
        renderer.add_draw(main_pass, draw);
    };
    for (const Batch& batch : opaque.list) {
        add(batch.draw);
    }
    std::ranges::stable_sort(blended, [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [distance, index] : blended) {
        add(blended_batches[index].draw);
    }
}

void MeshScene::define_shader(const std::string& name, engine_gpu::ShaderSource source,
                              engine_gpu::ShaderSource skinned, std::span<const std::byte> uniforms) {
    Shader shader{.source = std::move(source), .skinned = std::move(skinned)};
    // A uniform binding is a multiple of 16 bytes.
    std::vector<std::byte> data(uniforms.begin(), uniforms.end());
    data.resize(std::max<std::size_t>((data.size() + 15) / 16 * 16, 16));
    shader.layout = device_.create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Uniform, .size = static_cast<std::uint32_t>(data.size())}}});
    shader.uniforms = device_.create_buffer(BufferUsage::Uniform, std::span<const std::byte>(data));
    const std::array<BindGroupEntry, 1> entries{BindGroupEntry{.binding = 0, .buffer = shader.uniforms}};
    shader.group = device_.create_bind_group(shader.layout, entries);
    shaders_.insert_or_assign(name, std::move(shader));
}

void MeshScene::build(Shader& shader) {
    constexpr std::array<CullMode, 3> culls{CullMode::Back, CullMode::None, CullMode::Front};
    if (shader.building) {
        discard(*shader.building);
    }
    ShaderPipelines pipelines{};
    for (std::size_t i = 0; i < pipelines.size(); ++i) {
        const bool skinned = i >= culls.size();
        engine_gpu::PipelineDesc desc{.shader = skinned ? shader.skinned : shader.source,
                                      .vertex_buffers = {vertex_layout_, instance_layout_},
                                      .layouts = {frame_layout_, material_layout_, shader.layout},
                                      .color_formats = {scene_color_format},
                                      .depth = DepthState{.format = scene_depth_format, .write = true},
                                      .blend = BlendMode::Opaque,
                                      .cull = culls.at(i % culls.size()),
                                      .samples = scene_samples};
        if (skinned) {
            desc.vertex_buffers.push_back(skin_layout_);
            desc.layouts.push_back(joint_layout_);
        }
        pipelines.at(i) = device_.create_checked_pipeline(desc);
    }
    shader.building = pipelines;
    shader.started = true;
    shader.status = {.state = engine_gpu::PipelineState::Pending};
}

void MeshScene::discard(const ShaderPipelines& pipelines) {
    for (const engine_gpu::PipelineId id : pipelines) {
        if (id) {
            device_.destroy(id);
        }
    }
}

// Takes over the pipelines being built once all are ready, or drops them on the first failure.
void MeshScene::advance(Shader& shader) {
    if (!shader.started) {
        build(shader);
    }
    if (!shader.building) {
        return;
    }
    bool pending = false;
    for (const engine_gpu::PipelineId id : *shader.building) {
        const engine_gpu::PipelineStatus status = device_.pipeline_status(id);
        if (status.state == engine_gpu::PipelineState::Failed) {
            shader.status = status;
            discard(*shader.building);
            shader.building.reset();
            return;
        }
        pending = pending || status.state == engine_gpu::PipelineState::Pending;
    }
    if (pending) {
        return;
    }
    if (shader.ready) {
        discard(*shader.ready);
    }
    shader.ready = std::exchange(shader.building, std::nullopt);
    shader.status = {};
}

namespace {

/// A material's file followed by what the build appended to it, taken from the plain material built the same way.
std::string with_engine_code(const std::string& wgsl, const engine_gpu::ShaderSource& built) {
    return wgsl + "\n" + built.wgsl.substr(built.wgsl.find("// What the mesh shaders share"));
}

}  // namespace

void MeshScene::reload_shader(const std::string& name, const std::string& wgsl) {
    const auto found = shaders_.find(name);
    if (found == shaders_.end()) {
        return;
    }
    Shader& shader = found->second;
    std::string composed = with_engine_code(wgsl, material_plain_shader());
    if (composed == shader.source.wgsl) {
        return;
    }
    shader.source.wgsl = std::move(composed);
    shader.skinned.wgsl = with_engine_code(wgsl, material_plain_skinned_shader());
    // A material nobody has used yet is compiled when somebody does.
    if (found->second.started) {
        build(found->second);
    }
}

engine_gpu::PipelineStatus MeshScene::shader_status(const std::string& name) {
    const auto found = shaders_.find(name);
    if (found == shaders_.end()) {
        return {.state = engine_gpu::PipelineState::Failed, .message = "no material shader `" + name + "`"};
    }
    advance(found->second);
    return found->second.status;
}

}  // namespace retreat::engine_render
