#include "retreat_engine_render/mesh_scene.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "render_shaders_generated.hpp"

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

struct FrameData {
    glm::mat4 view_proj;
    glm::vec4 eye;
    glm::vec4 to_sun;
    glm::vec4 sun;
    glm::vec4 ambient;
};
struct ObjectData {
    glm::mat4 model;
    glm::mat4 normal;
    glm::vec4 color;
    glm::vec4 emissive;
    glm::vec4 params;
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

MeshScene::MeshScene(engine_gpu::GpuDevice& device) : device_(device) {
    frame_uniform_ = device.create_buffer(BufferUsage::Uniform, sizeof(FrameData));
    frame_layout_ = device.create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Uniform, .size = sizeof(FrameData)}}});
    object_layout_ = device.create_bind_group_layout(
        {.bindings = {
             {.binding = 0, .type = BindingType::Uniform, .dynamic_offset = true, .size = sizeof(ObjectData)}}});
    texture_layout_ = device.create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Texture, .stages = ShaderStages::Fragment},
                      {.binding = 1, .type = BindingType::Sampler, .stages = ShaderStages::Fragment},
                      {.binding = 2, .type = BindingType::Texture, .stages = ShaderStages::Fragment},
                      {.binding = 3, .type = BindingType::Sampler, .stages = ShaderStages::Fragment}}});
    const std::array<BindGroupEntry, 1> frame_entries{BindGroupEntry{.binding = 0, .buffer = frame_uniform_}};
    frame_group_ = device.create_bind_group(frame_layout_, frame_entries);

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
        }
    }
}

// Frees the GPU copies of assets nobody holds any more.
void MeshScene::release_dead() {
    std::erase_if(meshes_, [this](const auto& entry) {
        if (!entry.second.owner.expired()) {
            return false;
        }
        device_.destroy(entry.second.vertices);
        device_.destroy(entry.second.indices);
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

void MeshScene::add_to(Renderer& renderer, const SceneCamera& camera, const SceneLight& light,
                       std::span<const SceneItem> items) {
    release_dead();
    if (items.empty()) {
        return;
    }
    const float aspect = static_cast<float>(renderer.width()) / static_cast<float>(renderer.height());
    const glm::mat4 projection =
        glm::perspectiveRH_ZO(glm::radians(camera.fov_y_degrees), aspect, camera.near_plane, camera.far_plane);
    const glm::mat4 view = glm::lookAtRH(to_glm(camera.eye), to_glm(camera.target), glm::vec3(0, 1, 0));
    const FrameData frame{.view_proj = projection * view,
                          .eye = glm::vec4(to_glm(camera.eye), 1.0F),
                          .to_sun = glm::vec4(to_glm(light.to_sun), 0.0F),
                          .sun = glm::vec4(to_glm(light.sun), 0.0F),
                          .ambient = glm::vec4(to_glm(light.ambient), 0.0F)};
    device_.write_buffer(frame_uniform_, std::as_bytes(std::span<const FrameData, 1>(&frame, 1)));
    reserve_objects(items.size());

    std::vector<std::byte> objects(items.size() * object_stride);
    std::vector<Draw> blended_draws;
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
                       material.alpha_mode == AlphaMode::Mask ? material.alpha_cutoff : -1.0F, blend ? 1.0F : 0.0F}};
        const auto offset = static_cast<std::uint32_t>(i * object_stride);
        std::memcpy(&objects[offset], &data, sizeof(data));
        const std::size_t cull = material.double_sided ? 1 : (mirrored ? 2 : 0);
        const Draw draw{.pipeline = pipelines_.at(blend ? 1 : 0).at(cull),
                        .groups = {{{.group = frame_group_},
                                    {.group = object_group_, .dynamic_offset = offset},
                                    {.group = group_of(material)}}},
                        .vertex_buffers = {{{.buffer = mesh.vertices}}},
                        .index_buffer = mesh.indices,
                        .count = mesh.index_count};
        if (!blend) {
            renderer.add_draw(main_pass, draw);
            continue;
        }
        const glm::vec3 to_eye = glm::vec3(model * glm::vec4(to_glm(mesh.center), 1.0F)) - to_glm(camera.eye);
        blended.emplace_back(glm::dot(to_eye, to_eye), blended_draws.size());
        blended_draws.push_back(draw);
    }
    device_.write_buffer(object_uniforms_, objects);
    std::ranges::stable_sort(blended, [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [distance, index] : blended) {
        renderer.add_draw(main_pass, blended_draws[index]);
    }
}

}  // namespace retreat::engine_render
