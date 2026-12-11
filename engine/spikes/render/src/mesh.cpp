#include "mesh.hpp"

#include <cgltf.h>
#include <stb_image.h>

#include <array>
#include <glm/glm.hpp>
#include <memory>

namespace retreat_spike_render {
namespace {

Vertex make_vertex(const glm::vec3& position, const glm::vec3& normal, const glm::vec2& uv) {
    return {
        .position = {position.x, position.y, position.z}, .normal = {normal.x, normal.y, normal.z}, .uv = {uv.x, uv.y}};
}

Image checkerboard() {
    constexpr std::uint32_t size = 64;
    Image image{.width = size, .height = size, .rgba = {}};
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const bool light = ((x / 8) + (y / 8)) % 2 == 0;
            const std::uint8_t value = light ? 220 : 90;
            image.rgba.insert(image.rgba.end(), {value, value, static_cast<std::uint8_t>(light ? 200 : 140), 255});
        }
    }
    return image;
}

Image decode_png(const std::uint8_t* bytes, std::size_t size) {
    int width = 0;
    int height = 0;
    int channels = 0;
    const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(bytes, static_cast<int>(size), &width, &height, &channels, 4), &stbi_image_free);
    if (!pixels) {
        return {};
    }
    const auto length = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
    return {.width = static_cast<std::uint32_t>(width),
            .height = static_cast<std::uint32_t>(height),
            .rgba = std::vector<std::uint8_t>(pixels.get(), pixels.get() + length)};
}

}  // namespace

Mesh make_cube() {
    struct Face {
        glm::vec3 normal, u, v;  // cross(u, v) == normal
    };
    const std::array<Face, 6> faces{{{.normal = {1, 0, 0}, .u = {0, 0, -1}, .v = {0, 1, 0}},
                                     {.normal = {-1, 0, 0}, .u = {0, 0, 1}, .v = {0, 1, 0}},
                                     {.normal = {0, 1, 0}, .u = {1, 0, 0}, .v = {0, 0, -1}},
                                     {.normal = {0, -1, 0}, .u = {1, 0, 0}, .v = {0, 0, 1}},
                                     {.normal = {0, 0, 1}, .u = {1, 0, 0}, .v = {0, 1, 0}},
                                     {.normal = {0, 0, -1}, .u = {-1, 0, 0}, .v = {0, 1, 0}}}};
    const std::array<glm::vec2, 6> corners{{{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}}};
    Mesh mesh;
    mesh.base_color = checkerboard();
    for (const Face& face : faces) {
        for (const glm::vec2& corner : corners) {
            const glm::vec3 position = (face.normal + face.u * corner.x + face.v * corner.y) * 0.5F;
            const glm::vec2 uv{(corner.x + 1.0F) * 0.5F, (1.0F - corner.y) * 0.5F};
            mesh.vertices.push_back(make_vertex(position, face.normal, uv));
        }
    }
    return mesh;
}

Mesh load_glb_mesh(std::span<const std::byte> glb, float scale) {
    const cgltf_options options{};
    cgltf_data* parsed = nullptr;
    if (cgltf_parse(&options, glb.data(), glb.size(), &parsed) != cgltf_result_success) {
        return {};
    }
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, &cgltf_free);
    if (cgltf_load_buffers(&options, data.get(), nullptr) != cgltf_result_success || data->meshes_count == 0) {
        return {};
    }
    const cgltf_primitive& primitive = data->meshes[0].primitives[0];
    const cgltf_accessor* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
    const cgltf_accessor* uvs = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 0);
    if (positions == nullptr || uvs == nullptr) {
        return {};
    }

    Mesh mesh;
    const std::size_t count = primitive.indices != nullptr ? primitive.indices->count : positions->count;
    for (std::size_t first = 0; first + 2 < count; first += 3) {
        std::array<glm::vec3, 3> position{};
        std::array<glm::vec2, 3> uv{};
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const std::size_t index = primitive.indices != nullptr
                                          ? cgltf_accessor_read_index(primitive.indices, first + corner)
                                          : first + corner;
            cgltf_accessor_read_float(positions, index, &position[corner].x, 3);
            cgltf_accessor_read_float(uvs, index, &uv[corner].x, 2);
            position[corner] *= scale;
        }
        const glm::vec3 normal = glm::normalize(glm::cross(position[1] - position[0], position[2] - position[0]));
        for (std::size_t corner = 0; corner < 3; ++corner) {
            mesh.vertices.push_back(make_vertex(position[corner], normal, uv[corner]));
        }
    }

    const cgltf_material* material = primitive.material;
    if (material != nullptr && material->pbr_metallic_roughness.base_color_texture.texture != nullptr) {
        const cgltf_image* image = material->pbr_metallic_roughness.base_color_texture.texture->image;
        if (image != nullptr && image->buffer_view != nullptr) {
            const auto* bytes = static_cast<const std::uint8_t*>(cgltf_buffer_view_data(image->buffer_view));
            mesh.base_color = decode_png(bytes, image->buffer_view->size);
        }
    }
    return mesh;
}

}  // namespace retreat_spike_render
