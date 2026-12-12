#include "retreat_engine_platform/frame_renderer.hpp"

#include <array>
#include <cstddef>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <span>
#include <vector>

#include "shaders_generated.hpp"

namespace retreat::engine_platform {
namespace {

using engine_gpu::BindGroupEntry;
using engine_gpu::BindingKind;
using engine_gpu::BindingLayout;
using engine_gpu::BufferUsage;
using engine_gpu::TextureFormat;
using engine_gpu::TextureUsage;
using engine_gpu::VertexAttribute;
using engine_gpu::VertexBufferLayout;
using engine_gpu::VertexFormat;

// position, normal, color.
constexpr std::size_t floats_per_vertex = 9;
// view_proj, model (16 floats each), light direction (4).
constexpr std::size_t frame_floats = 36;
constexpr std::size_t model_float = 16;
constexpr std::size_t light_float = 32;

struct Face {
    glm::vec3 normal;
    glm::vec3 color;
};

// One quad per face, wound counter-clockwise seen from outside. `u` and `v` span the face with u x v = normal.
std::vector<float> cube_vertices() {
    const std::array<Face, 6> faces{{{.normal = {1, 0, 0}, .color = {0.90F, 0.25F, 0.25F}},
                                     {.normal = {-1, 0, 0}, .color = {0.25F, 0.80F, 0.85F}},
                                     {.normal = {0, 1, 0}, .color = {0.30F, 0.85F, 0.35F}},
                                     {.normal = {0, -1, 0}, .color = {0.85F, 0.30F, 0.80F}},
                                     {.normal = {0, 0, 1}, .color = {0.30F, 0.40F, 0.95F}},
                                     {.normal = {0, 0, -1}, .color = {0.95F, 0.85F, 0.30F}}}};
    std::vector<float> out;
    for (const Face& face : faces) {
        // Any axis not parallel to the normal gives a tangent.
        const glm::vec3 helper = std::abs(face.normal.y) > 0.5F ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        const glm::vec3 u = glm::normalize(glm::cross(helper, face.normal));
        const glm::vec3 v = glm::cross(face.normal, u);
        const glm::vec3 centre = face.normal * 0.5F;
        const std::array<glm::vec3, 4> corners{centre - u * 0.5F - v * 0.5F, centre + u * 0.5F - v * 0.5F,
                                               centre + u * 0.5F + v * 0.5F, centre - u * 0.5F + v * 0.5F};
        for (const std::size_t index : {0U, 1U, 2U, 0U, 2U, 3U}) {
            const glm::vec3& at = corners.at(index);
            out.insert(out.end(), {at.x, at.y, at.z, face.normal.x, face.normal.y, face.normal.z, face.color.x,
                                   face.color.y, face.color.z});
        }
    }
    return out;
}

template <typename T>
std::span<const std::byte> bytes_of(const std::vector<T>& values) {
    return std::as_bytes(std::span<const T>(values));
}

}  // namespace

FrameRenderer::FrameRenderer(engine_gpu::GpuDevice& device, std::uint32_t width, std::uint32_t height)
    : device_(device), width_(width), height_(height) {
    const auto target = [&](TextureFormat format) {
        return device.create_texture(
            {.width = width, .height = height, .format = format, .usage = TextureUsage::RenderTarget}, {});
    };
    color_ = target(TextureFormat::Rgba8Unorm);
    depth_ = target(TextureFormat::Depth24Plus);

    const std::vector<float> vertices = cube_vertices();
    cube_vertices_ = device.create_buffer(BufferUsage::Vertex, bytes_of(vertices));
    const std::vector<float> frame(frame_floats, 0.0F);
    frame_uniform_ = device.create_buffer(BufferUsage::Uniform, bytes_of(frame));

    const auto stride = static_cast<std::uint32_t>(floats_per_vertex * sizeof(float));
    const auto attribute = [](std::uint32_t location, std::size_t first_float) {
        return VertexAttribute{.location = location,
                               .format = VertexFormat::Float32x3,
                               .offset = static_cast<std::uint32_t>(first_float * sizeof(float))};
    };
    pipeline_ = device.create_pipeline(
        {.shader = test_mesh_shader(),
         .vertex_buffers = {VertexBufferLayout{.stride = stride,
                                               .per_instance = false,
                                               .attributes = {attribute(0, 0), attribute(1, 3), attribute(2, 6)}}},
         .bindings = {BindingLayout{.binding = 0, .kind = BindingKind::Uniform, .name = "frame"}},
         .color_format = TextureFormat::Rgba8Unorm,
         .depth = true});
    const std::array<BindGroupEntry, 1> entries{
        BindGroupEntry{.binding = 0, .buffer = frame_uniform_, .texture = {}, .sampler = {}}};
    bind_group_ = device.create_bind_group(pipeline_, entries);
}

void FrameRenderer::render(const FrameParams& params) {
    std::vector<engine_gpu::Draw> draws;
    if (params.cube_shown) {
        const float aspect = static_cast<float>(width_) / static_cast<float>(height_);
        const glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(45.0F), aspect, 0.1F, 50.0F);
        const glm::mat4 view =
            glm::lookAtRH(glm::vec3(1.8F, 1.4F, 2.6F), glm::vec3(0.0F, 0.0F, 0.0F), glm::vec3(0.0F, 1.0F, 0.0F));
        const glm::mat4 view_proj = projection * view;
        const glm::mat4 model = glm::rotate(glm::mat4(1.0F), params.cube_angle, glm::vec3(0.0F, 1.0F, 0.0F));
        std::vector<float> frame(frame_floats, 0.0F);
        std::memcpy(frame.data(), glm::value_ptr(view_proj), sizeof(glm::mat4));
        std::memcpy(frame.data() + model_float, glm::value_ptr(model), sizeof(glm::mat4));
        frame[light_float] = 0.4F;
        frame[light_float + 1] = 1.0F;
        frame[light_float + 2] = 0.6F;
        device_.write_buffer(frame_uniform_, bytes_of(frame));
        draws.push_back(
            {.pipeline = pipeline_, .bind_group = bind_group_, .vertex_buffers = {cube_vertices_}, .vertex_count = 36});
    }
    device_.render(
        {.color = color_, .depth = depth_, .clear_color = {params.clear_r, params.clear_g, params.clear_b, 1.0F}},
        draws);
}

}  // namespace retreat::engine_platform
