#include "retreat_engine_render/test_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <numbers>
#include <span>
#include <vector>

#include "render_shaders_generated.hpp"
#include "retreat_engine_gpu/image.hpp"

namespace retreat::engine_render {

using engine_gpu::AddressMode;
using engine_gpu::BindGroupEntry;
using engine_gpu::BindingDesc;
using engine_gpu::BindingType;
using engine_gpu::BlendMode;
using engine_gpu::BufferUsage;
using engine_gpu::CompareFunction;
using engine_gpu::CullMode;
using engine_gpu::DepthState;
using engine_gpu::Draw;
using engine_gpu::Filter;
using engine_gpu::GpuDevice;
using engine_gpu::MipLevel;
using engine_gpu::PipelineDesc;
using engine_gpu::PipelineId;
using engine_gpu::ShaderStages;
using engine_gpu::srgb_to_linear;
using engine_gpu::TextureFormat;
using engine_gpu::VertexBufferLayout;
using engine_gpu::VertexFormat;

namespace {

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
};
struct FrameData {
    glm::mat4 view_proj;
    glm::mat4 light_view_proj;
    glm::vec4 light_direction;
};
struct ObjectData {
    glm::mat4 model;
    glm::vec4 color;
};
struct Instance {
    glm::vec4 offset_scale;
    std::uint32_t color = 0;  // RGBA8, linear
};
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};

constexpr std::uint32_t cube_faces = 6;
constexpr std::uint32_t indices_per_face = 6;
constexpr int field_side = 6;
constexpr float field_middle = static_cast<float>(field_side) / 2.0F;
// Six face draws of the cube, the ground, the field's objects and the pane.
constexpr std::uint32_t object_slots = cube_faces + 1 + field_side * field_side + 1;
constexpr std::uint32_t object_stride = engine_gpu::uniform_offset_alignment;
constexpr std::uint32_t texture_size = 128;

// A unit cube, four vertices per face, faces in the order +x -x +y -y +z -z, CCW seen from outside.
MeshData cube_mesh() {
    MeshData mesh;
    const std::array<glm::vec3, cube_faces> normals{
        {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
    for (const glm::vec3& normal : normals) {
        const glm::vec3 helper = std::abs(normal.y) > 0.5F ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        const glm::vec3 u = glm::normalize(glm::cross(helper, normal));
        const glm::vec3 v = glm::cross(normal, u);
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (const glm::vec2 corner : {glm::vec2(0, 0), glm::vec2(1, 0), glm::vec2(1, 1), glm::vec2(0, 1)}) {
            mesh.vertices.push_back(
                {.position = (normal + u * (corner.x * 2.0F - 1.0F) + v * (corner.y * 2.0F - 1.0F)) * 0.5F,
                 .normal = normal,
                 .uv = corner});
        }
        for (const std::uint32_t index : {0U, 1U, 2U, 0U, 2U, 3U}) {
            mesh.indices.push_back(first + index);
        }
    }
    return mesh;
}

// A sphere of radius 0.5.
MeshData sphere_mesh(std::uint32_t rings, std::uint32_t segments) {
    MeshData mesh;
    for (std::uint32_t ring = 0; ring <= rings; ++ring) {
        const float v = static_cast<float>(ring) / static_cast<float>(rings);
        const float polar = v * std::numbers::pi_v<float>;
        for (std::uint32_t segment = 0; segment <= segments; ++segment) {
            const float u = static_cast<float>(segment) / static_cast<float>(segments);
            const float azimuth = u * 2.0F * std::numbers::pi_v<float>;
            const glm::vec3 normal(std::sin(polar) * std::cos(azimuth), std::cos(polar),
                                   -std::sin(polar) * std::sin(azimuth));
            mesh.vertices.push_back({.position = normal * 0.5F, .normal = normal, .uv = {u * 2.0F, v}});
        }
    }
    const std::uint32_t row = segments + 1;
    for (std::uint32_t ring = 0; ring < rings; ++ring) {
        for (std::uint32_t segment = 0; segment < segments; ++segment) {
            const std::uint32_t a = ring * row + segment;
            const std::uint32_t b = a + row;
            mesh.indices.insert(mesh.indices.end(), {a, b, b + 1, a, b + 1, a + 1});
        }
    }
    return mesh;
}

template <typename T>
std::span<const std::byte> bytes_of(const std::vector<T>& values) {
    return std::as_bytes(std::span<const T>(values));
}

glm::vec4 linear(float red, float green, float blue, float alpha = 1.0F) {
    return {srgb_to_linear(red), srgb_to_linear(green), srgb_to_linear(blue), alpha};
}

std::uint32_t pack(const glm::vec4& color) {
    std::uint32_t out = 0;
    for (int channel = 0; channel < 4; ++channel) {
        const auto value = static_cast<std::uint32_t>(std::lround(std::clamp(color[channel], 0.0F, 1.0F) * 255.0F));
        out |= value << static_cast<std::uint32_t>(8 * channel);
    }
    return out;
}

// 0 white, 1 a checker, 2 stripes.
std::vector<std::uint8_t> pattern(std::size_t kind) {
    std::vector<std::uint8_t> pixels(std::size_t{texture_size} * texture_size * 4, 255);
    for (std::size_t y = 0; y < texture_size; ++y) {
        for (std::size_t x = 0; x < texture_size; ++x) {
            const bool dark = (kind == 1 && ((x / 16 + y / 16) % 2) == 0) || (kind == 2 && (y / 16) % 2 == 0);
            if (dark) {
                const std::size_t at = (y * texture_size + x) * 4;
                pixels[at] = pixels[at + 1] = pixels[at + 2] = 110;
            }
        }
    }
    return pixels;
}

}  // namespace

TestScene::TestScene(GpuDevice& device) : device_(device) {
    const auto upload = [&device](const MeshData& data) {
        return Mesh{.vertices = device.create_buffer(BufferUsage::Vertex, bytes_of(data.vertices)),
                    .indices = device.create_buffer(BufferUsage::Index, bytes_of(data.indices)),
                    .index_count = static_cast<std::uint32_t>(data.indices.size())};
    };
    cube_ = upload(cube_mesh());
    sphere_ = upload(sphere_mesh(16, 32));
    frame_uniform_ = device.create_buffer(BufferUsage::Uniform, sizeof(FrameData));
    object_uniforms_ = device.create_buffer(BufferUsage::Uniform, std::size_t{object_slots} * object_stride);
    create_textures();

    const BindingDesc frame_binding{.binding = 0, .type = BindingType::Uniform, .size = sizeof(FrameData)};
    frame_layout_ = device.create_bind_group_layout({.bindings = {frame_binding}});
    lit_frame_layout_ = device.create_bind_group_layout(
        {.bindings = {frame_binding,
                      {.binding = 1, .type = BindingType::DepthTexture, .stages = ShaderStages::Fragment},
                      {.binding = 2, .type = BindingType::ComparisonSampler, .stages = ShaderStages::Fragment}}});
    object_layout_ = device.create_bind_group_layout(
        {.bindings = {
             {.binding = 0, .type = BindingType::Uniform, .dynamic_offset = true, .size = sizeof(ObjectData)}}});
    texture_layout_ = device.create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Texture, .stages = ShaderStages::Fragment},
                      {.binding = 1, .type = BindingType::Sampler, .stages = ShaderStages::Fragment}}});

    const std::array<BindGroupEntry, 1> frame_entries{BindGroupEntry{.binding = 0, .buffer = frame_uniform_}};
    frame_group_ = device.create_bind_group(frame_layout_, frame_entries);
    const std::array<BindGroupEntry, 1> object_entries{BindGroupEntry{.binding = 0, .buffer = object_uniforms_}};
    object_group_ = device.create_bind_group(object_layout_, object_entries);
    for (std::size_t i = 0; i < textures_.size(); ++i) {
        const std::array<BindGroupEntry, 2> entries{BindGroupEntry{.binding = 0, .texture = textures_.at(i)},
                                                    BindGroupEntry{.binding = 1, .sampler = albedo_sampler_}};
        texture_groups_.at(i) = device.create_bind_group(texture_layout_, entries);
    }

    const VertexBufferLayout mesh_vertices{
        .stride = sizeof(Vertex),
        .attributes = {{.location = 0, .format = VertexFormat::Float32x3, .offset = offsetof(Vertex, position)},
                       {.location = 1, .format = VertexFormat::Float32x3, .offset = offsetof(Vertex, normal)},
                       {.location = 2, .format = VertexFormat::Float32x2, .offset = offsetof(Vertex, uv)}}};
    PipelineDesc mesh{.shader = mesh_shader(),
                      .vertex_buffers = {mesh_vertices},
                      .layouts = {lit_frame_layout_, object_layout_, texture_layout_},
                      .color_formats = {scene_color_format},
                      .depth = DepthState{.format = scene_depth_format},
                      .samples = scene_samples};
    mesh_pipeline_ = device.create_pipeline(mesh);
    mesh.blend = BlendMode::Alpha;
    mesh.cull = CullMode::None;
    mesh.depth = DepthState{.format = scene_depth_format, .write = false};
    pane_pipeline_ = device.create_pipeline(mesh);

    shadow_pipeline_ =
        device.create_pipeline({.shader = shadow_depth_shader(),
                                .vertex_buffers = {mesh_vertices},
                                .layouts = {frame_layout_, object_layout_},
                                .depth = DepthState{.format = shadow_map_format, .bias = 2, .bias_slope = 2.0F}});

    instanced_pipeline_ = device.create_pipeline(
        {.shader = instanced_shader(),
         .vertex_buffers =
             {mesh_vertices,
              {.stride = sizeof(Instance),
               .per_instance = true,
               .attributes = {{.location = 3, .format = VertexFormat::Float32x4, .offset = 0},
                              {.location = 4, .format = VertexFormat::Unorm8x4, .offset = offsetof(Instance, color)}}}},
         .layouts = {frame_layout_},
         .color_formats = {scene_color_format},
         .depth = DepthState{.format = scene_depth_format},
         .samples = scene_samples});
}

void TestScene::create_textures() {
    for (std::size_t i = 0; i < textures_.size(); ++i) {
        const std::vector<std::uint8_t> pixels = pattern(i);
        const std::vector<MipLevel> levels = engine_gpu::mip_chain(texture_size, texture_size, pixels);
        textures_.at(i) = device_.create_texture({.width = texture_size,
                                                  .height = texture_size,
                                                  .format = TextureFormat::Rgba8UnormSrgb,
                                                  .mip_levels = static_cast<std::uint32_t>(levels.size())});
        for (std::size_t level = 0; level < levels.size(); ++level) {
            device_.write_texture(textures_.at(i), static_cast<std::uint32_t>(level), levels[level].rgba);
        }
    }
    albedo_sampler_ = device_.create_sampler({.max_anisotropy = 8});
    shadow_sampler_ = device_.create_sampler(
        {.mip_filter = Filter::Nearest, .address = AddressMode::ClampToEdge, .compare = CompareFunction::LessEqual});
}

// Destroys the previous instance buffer: the deferred release keeps any recorded pass whole.
void TestScene::create_instances(std::uint32_t count) {
    if (instance_capacity_ == count) {
        return;
    }
    if (instance_buffer_) {
        device_.destroy(instance_buffer_);
    }
    const auto side = static_cast<std::uint32_t>(std::ceil(std::cbrt(static_cast<float>(count))));
    std::vector<Instance> instances(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t row = i / side % side;
        const std::uint32_t layer = i / side / side;
        const glm::vec3 cell(static_cast<float>(i % side), static_cast<float>(row), static_cast<float>(layer));
        const glm::vec3 unit = (cell + 0.5F) / static_cast<float>(side);
        const glm::vec3 at = (unit - 0.5F) * 10.0F + glm::vec3(0.0F, 6.0F, -4.0F);
        instances[i] = {.offset_scale = glm::vec4(at, 5.0F / static_cast<float>(side)),
                        .color = pack(glm::vec4(unit, 1.0F))};
    }
    instance_buffer_ = device_.create_buffer(BufferUsage::Vertex, bytes_of(instances));
    instance_capacity_ = count;
}

// The group that samples the shadow map is rebuilt when the graph recreated its targets.
void TestScene::bind_shadow_map(const Renderer& renderer) {
    if (lit_frame_group_ && shadow_generation_ == renderer.graph().generation()) {
        return;
    }
    if (lit_frame_group_) {
        device_.destroy(lit_frame_group_);
    }
    const std::array<BindGroupEntry, 3> entries{
        BindGroupEntry{.binding = 0, .buffer = frame_uniform_},
        BindGroupEntry{.binding = 1, .texture = renderer.graph().texture(shadow_map_target)},
        BindGroupEntry{.binding = 2, .sampler = shadow_sampler_}};
    lit_frame_group_ = device_.create_bind_group(lit_frame_layout_, entries);
    shadow_generation_ = renderer.graph().generation();
}

void TestScene::add_to(Renderer& renderer, const TestSceneParams& params) {
    const std::uint32_t instances = std::min(params.instances, max_test_instances);
    if (!params.cube && !params.field && instances == 0) {
        return;
    }
    bind_shadow_map(renderer);

    const bool wide = params.field || instances != 0;
    const float aspect = static_cast<float>(renderer.width()) / static_cast<float>(renderer.height());
    const glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(45.0F), aspect, 0.1F, 100.0F);
    const glm::vec3 eye = wide ? glm::vec3(7.0F, 9.0F, 12.0F) : glm::vec3(1.8F, 1.4F, 2.6F);
    const glm::mat4 view = glm::lookAtRH(eye, glm::vec3(0.0F, wide ? 1.0F : 0.0F, 0.0F), glm::vec3(0, 1, 0));
    const glm::vec3 to_light = glm::normalize(glm::vec3(0.4F, 1.0F, 0.6F));
    const glm::mat4 light_view = glm::lookAtRH(to_light * 20.0F, glm::vec3(0.0F), glm::vec3(0, 1, 0));
    const glm::mat4 light_projection = glm::orthoRH_ZO(-9.0F, 9.0F, -9.0F, 9.0F, 1.0F, 40.0F);
    const FrameData frame{.view_proj = projection * view,
                          .light_view_proj = light_projection * light_view,
                          .light_direction = glm::vec4(to_light, 0.0F)};
    device_.write_buffer(frame_uniform_, std::as_bytes(std::span<const FrameData, 1>(&frame, 1)));

    std::vector<std::byte> objects(std::size_t{object_slots} * object_stride);
    std::uint32_t slot = 0;
    // One object: its uniform block, its draw in "main" and, if it casts, in "shadow".
    const auto add = [&](const Mesh& mesh, const ObjectData& data, std::size_t texture, bool casts, PipelineId pipeline,
                         std::uint32_t first, std::uint32_t count) {
        const std::uint32_t offset = slot++ * object_stride;
        std::memcpy(&objects[offset], &data, sizeof(data));
        Draw draw{.pipeline = pipeline,
                  .groups = {{{.group = lit_frame_group_},
                              {.group = object_group_, .dynamic_offset = offset},
                              {.group = texture_groups_.at(texture)}}},
                  .vertex_buffers = {{{.buffer = mesh.vertices}}},
                  .index_buffer = mesh.indices,
                  .first = first,
                  .count = count};
        renderer.add_draw(main_pass, draw);
        if (casts) {
            draw.pipeline = shadow_pipeline_;
            draw.groups = {{{.group = frame_group_}, {.group = object_group_, .dynamic_offset = offset}}};
            renderer.add_draw(shadow_pass, draw);
        }
    };
    const glm::vec3 up(0.0F, 1.0F, 0.0F);
    if (params.cube) {
        const std::array<glm::vec4, cube_faces> colors{{linear(0.90F, 0.25F, 0.25F), linear(0.25F, 0.80F, 0.85F),
                                                        linear(0.30F, 0.85F, 0.35F), linear(0.85F, 0.30F, 0.80F),
                                                        linear(0.30F, 0.40F, 0.95F), linear(0.95F, 0.85F, 0.30F)}};
        const glm::mat4 model = glm::rotate(glm::mat4(1.0F), params.angle, up);
        for (std::uint32_t face = 0; face < cube_faces; ++face) {
            add(cube_, {.model = model, .color = colors.at(face)}, 0, true, mesh_pipeline_, face * indices_per_face,
                indices_per_face);
        }
    }
    if (params.field) {
        const glm::mat4 ground =
            glm::scale(glm::translate(glm::mat4(1.0F), glm::vec3(0.0F, -0.75F, 0.0F)), glm::vec3(14.0F, 0.2F, 14.0F));
        add(cube_, {.model = ground, .color = linear(0.75F, 0.75F, 0.72F)}, 1, false, mesh_pipeline_, 0,
            cube_.index_count);
        for (int x = 0; x < field_side; ++x) {
            for (int z = 0; z < field_side; ++z) {
                const bool round = (x + z) % 2 == 0;
                const glm::vec3 at((static_cast<float>(x) - field_middle) * 1.8F + 0.9F,
                                   0.1F + 0.35F * static_cast<float>((x * 3 + z) % 4),
                                   (static_cast<float>(z) - field_middle) * 1.8F + 0.9F);
                const float turn = params.angle + static_cast<float>(x * field_side + z);
                const Mesh& mesh = round ? sphere_ : cube_;
                add(mesh,
                    {.model = glm::rotate(glm::translate(glm::mat4(1.0F), at), turn, up),
                     .color =
                         linear(0.3F + 0.13F * static_cast<float>(x), 0.55F, 0.3F + 0.13F * static_cast<float>(z))},
                    static_cast<std::size_t>((x + 2 * z) % 3), true, mesh_pipeline_, 0, mesh.index_count);
            }
        }
    }
    if (instances != 0) {
        create_instances(instances);
        renderer.add_draw(main_pass, {.pipeline = instanced_pipeline_,
                                      .groups = {{{.group = frame_group_}}},
                                      .vertex_buffers = {{{.buffer = cube_.vertices}, {.buffer = instance_buffer_}}},
                                      .index_buffer = cube_.indices,
                                      .count = cube_.index_count,
                                      .instance_count = instances});
    }
    if (params.field) {
        // Last: blended over what is behind it.
        const glm::mat4 pane =
            glm::scale(glm::translate(glm::mat4(1.0F), glm::vec3(1.5F, 1.0F, 5.0F)), glm::vec3(5.0F, 3.0F, 0.05F));
        add(cube_, {.model = pane, .color = linear(0.35F, 0.6F, 1.0F, 0.4F)}, 0, false, pane_pipeline_,
            4 * indices_per_face, indices_per_face);
    }
    device_.write_buffer(object_uniforms_, objects);
}

}  // namespace retreat::engine_render
