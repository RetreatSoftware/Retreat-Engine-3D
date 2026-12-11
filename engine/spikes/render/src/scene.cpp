#include "scene.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <utility>

#include "mesh.hpp"
#include "shaders_generated.hpp"

namespace retreat_spike_render {
namespace {

constexpr float fox_scale = 0.01F;
// Frame uniform: mat4 view_proj, vec4 light_direction, vec4 time.
constexpr std::size_t frame_floats = 24;
constexpr std::size_t time_float = 20;

VertexBufferLayout vertex_layout() {
    return {.stride = sizeof(Vertex),
            .per_instance = false,
            .attributes = {{.location = 0, .format = VertexFormat::Float32x3, .offset = offsetof(Vertex, position)},
                           {.location = 1, .format = VertexFormat::Float32x3, .offset = offsetof(Vertex, normal)},
                           {.location = 2, .format = VertexFormat::Float32x2, .offset = offsetof(Vertex, uv)}}};
}

/// One model matrix per instance, a column per attribute (locations 3 to 6).
VertexBufferLayout instance_layout() {
    VertexBufferLayout layout{.stride = sizeof(glm::mat4), .per_instance = true, .attributes = {}};
    for (std::uint32_t column = 0; column < 4; ++column) {
        layout.attributes.push_back({.location = 3 + column,
                                     .format = VertexFormat::Float32x4,
                                     .offset = column * static_cast<std::uint32_t>(sizeof(glm::vec4))});
    }
    return layout;
}

BindingLayout binding_layout(std::uint32_t binding, BindingKind kind, const char* name) {
    return {.binding = binding, .kind = kind, .name = name};
}

BindGroupEntry buffer_entry(std::uint32_t binding, BufferId buffer) {
    return {.binding = binding, .buffer = buffer, .texture = {}, .sampler = {}};
}

PipelineDesc pipeline_desc(ShaderSource shader, std::vector<BindingLayout> bindings) {
    return {.shader = std::move(shader),
            .vertex_buffers = {vertex_layout(), instance_layout()},
            .bindings = std::move(bindings),
            .color_format = TextureFormat::Rgba8Unorm,
            .depth = true};
}

template <typename T>
std::span<const std::byte> bytes_of(const std::vector<T>& values) {
    return std::as_bytes(std::span<const T>(values));
}

Draw instanced_draw(GpuDevice& device, PipelineId pipeline, BindGroupId bind_group, const Mesh& mesh,
                    const std::vector<glm::mat4>& models) {
    return {.pipeline = pipeline,
            .bind_group = bind_group,
            .vertex_buffers = {device.create_buffer(BufferUsage::Vertex, bytes_of(mesh.vertices)),
                               device.create_buffer(BufferUsage::Vertex, bytes_of(models))},
            .vertex_count = static_cast<std::uint32_t>(mesh.vertices.size()),
            .instance_count = static_cast<std::uint32_t>(models.size())};
}

}  // namespace

Scene::Scene(GpuDevice& device, std::span<const std::byte> fox_glb, const SceneConfig& config)
    : device_(device), frame_data_(frame_floats, 0.0F) {
    const auto render_target = [&](TextureFormat format) {
        return device.create_texture(
            {.width = config.width, .height = config.height, .format = format, .usage = TextureUsage::RenderTarget},
            {});
    };
    color_ = render_target(TextureFormat::Rgba8Unorm);
    depth_ = render_target(TextureFormat::Depth24Plus);

    glm::vec3 eye{1.3F, 0.95F, 2.1F};
    const glm::vec3 target{0.15F, 0.3F, 0.0F};
    float far_plane = 50.0F;
    std::vector<glm::mat4> cubes;
    if (config.instances > 0) {
        const auto side = static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<float>(config.instances))));
        const float half = static_cast<float>(side) * 0.5F;
        for (std::uint32_t i = 0; i < config.instances; ++i) {
            const std::uint32_t column = i % side;
            const std::uint32_t row = i / side;
            const glm::vec3 at{static_cast<float>(column) - half, 0.0F, static_cast<float>(row) - half};
            cubes.push_back(glm::scale(glm::translate(glm::mat4(1.0F), at), glm::vec3(0.6F)));
        }
        eye = {0.0F, half * 1.2F + 2.0F, half * 1.8F + 2.0F};
        far_plane = half * 8.0F + 50.0F;
    }
    const float aspect = static_cast<float>(config.width) / static_cast<float>(config.height);
    const glm::mat4 view_proj = glm::perspectiveRH_ZO(glm::radians(45.0F), aspect, 0.1F, far_plane) *
                                glm::lookAtRH(eye, target, glm::vec3(0.0F, 1.0F, 0.0F));
    std::memcpy(frame_data_.data(), glm::value_ptr(view_proj), sizeof(view_proj));
    frame_data_[16] = 0.4F;
    frame_data_[17] = 1.0F;
    frame_data_[18] = 0.6F;
    frame_uniform_ = device.create_buffer(BufferUsage::Uniform, bytes_of(frame_data_));

    const SamplerId sampler = device.create_sampler({});
    const PipelineId lit =
        device.create_pipeline(pipeline_desc(lit_shader(), {binding_layout(0, BindingKind::Uniform, "frame"),
                                                            binding_layout(1, BindingKind::Texture, "base_texture"),
                                                            binding_layout(2, BindingKind::Sampler, "base_sampler")}));

    const auto add_textured = [&](const Mesh& mesh, const std::vector<glm::mat4>& models) {
        const TextureId texture = device.create_texture({.width = mesh.base_color.width,
                                                         .height = mesh.base_color.height,
                                                         .format = TextureFormat::Rgba8UnormSrgb,
                                                         .usage = TextureUsage::Sampled},
                                                        mesh.base_color.rgba);
        const std::array<BindGroupEntry, 3> entries{
            buffer_entry(0, frame_uniform_),
            BindGroupEntry{.binding = 1, .buffer = {}, .texture = texture, .sampler = {}},
            BindGroupEntry{.binding = 2, .buffer = {}, .texture = {}, .sampler = sampler}};
        draws_.push_back(instanced_draw(device, lit, device.create_bind_group(lit, entries), mesh, models));
    };

    if (config.instances > 0) {
        add_textured(make_cube(), cubes);
        return;
    }
    add_textured(load_glb_mesh(fox_glb, fox_scale), {glm::mat4(1.0F)});

    const PipelineId stripes =
        device.create_pipeline(pipeline_desc(stripes_shader(), {binding_layout(0, BindingKind::Uniform, "frame"),
                                                                binding_layout(1, BindingKind::Uniform, "settings")}));
    // StripesSettings: first_color, second_color, shape (stripes per unit, speed).
    const std::vector<float> settings{0.95F, 0.75F, 0.1F, 1.0F, 0.1F, 0.25F, 0.7F, 1.0F, 5.0F, 1.0F, 0.0F, 0.0F};
    const std::array<BindGroupEntry, 2> entries{
        buffer_entry(0, frame_uniform_),
        buffer_entry(1, device.create_buffer(BufferUsage::Uniform, bytes_of(settings)))};
    const std::vector<glm::mat4> models{
        glm::scale(glm::translate(glm::mat4(1.0F), glm::vec3(0.75F, 0.25F, -0.1F)), glm::vec3(0.5F))};
    draws_.push_back(instanced_draw(device, stripes, device.create_bind_group(stripes, entries), make_cube(), models));
}

void Scene::render(float seconds) {
    frame_data_[time_float] = seconds;
    device_.write_buffer(frame_uniform_, bytes_of(frame_data_));
    device_.render({.color = color_, .depth = depth_, .clear_color = {0.05F, 0.07F, 0.1F, 1.0F}}, draws_);
}

}  // namespace retreat_spike_render
