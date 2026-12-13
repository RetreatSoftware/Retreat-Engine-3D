#include "retreat_engine_assets/shapes.hpp"

#include <array>
#include <cmath>
#include <numbers>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_gpu/image.hpp"

namespace retreat::engine_assets {

namespace {

using coresdk_math::Vec3;

// One square face around `normal`, of half side `half`, `half` away from the origin when `lift` is 1.
void add_face(MeshAsset& mesh, Vec3 normal, float half, float lift) {
    const Vec3 helper = normal.y != 0.0F ? Vec3{1.0F, 0.0F, 0.0F} : Vec3{0.0F, 1.0F, 0.0F};
    const Vec3 u = coresdk_math::cross(helper, normal);
    const Vec3 v = coresdk_math::cross(normal, u);
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    constexpr std::array<std::array<float, 2>, 4> corners{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    for (const auto& corner : corners) {
        const Vec3 at =
            normal * (half * lift) + u * ((corner[0] * 2.0F - 1.0F) * half) + v * ((corner[1] * 2.0F - 1.0F) * half);
        mesh.vertices.push_back({.position = {at.x, at.y, at.z},
                                 .normal = {normal.x, normal.y, normal.z},
                                 .uv = {corner[0], corner[1]},
                                 .color = {1.0F, 1.0F, 1.0F, 1.0F}});
    }
    for (const std::uint32_t index : {0U, 1U, 2U, 0U, 2U, 3U}) {
        mesh.indices.push_back(first + index);
    }
}

// A sphere of `radius` whose halves are pushed `half_height` apart (a sphere when it is 0). Drawing only, so libm
// is fine here.
std::shared_ptr<const MeshAsset> round_mesh(float half_height, float radius) {
    constexpr std::uint32_t slices = 24;
    constexpr std::uint32_t stacks = 16;  // even: the equator is a ring of its own in each half
    auto mesh = std::make_shared<MeshAsset>();
    std::uint32_t rings = 0;
    for (const bool top : {true, false}) {
        const std::uint32_t first = top ? 0U : stacks / 2;
        for (std::uint32_t stack = first; stack <= first + stacks / 2; ++stack) {
            const float polar = std::numbers::pi_v<float> * static_cast<float>(stack) / stacks;
            for (std::uint32_t slice = 0; slice <= slices; ++slice) {
                const float around = 2.0F * std::numbers::pi_v<float> * static_cast<float>(slice) / slices;
                const Vec3 n{std::sin(polar) * std::cos(around), std::cos(polar), -std::sin(polar) * std::sin(around)};
                const Vec3 at = n * radius + Vec3{0.0F, top ? half_height : -half_height, 0.0F};
                mesh->vertices.push_back(
                    {.position = {at.x, at.y, at.z},
                     .normal = {n.x, n.y, n.z},
                     .uv = {static_cast<float>(slice) / slices, static_cast<float>(stack) / stacks},
                     .color = {1.0F, 1.0F, 1.0F, 1.0F}});
            }
            ++rings;
        }
    }
    for (std::uint32_t ring = 0; ring + 1 < rings; ++ring) {
        for (std::uint32_t slice = 0; slice < slices; ++slice) {
            const std::uint32_t a = ring * (slices + 1) + slice;
            const std::uint32_t b = a + slices + 1;
            for (const std::uint32_t index : {a, b, b + 1, a, b + 1, a + 1}) {
                mesh->indices.push_back(index);
            }
        }
    }
    return mesh;
}

}  // namespace

std::shared_ptr<const MeshAsset> plane_mesh(float size) {
    auto mesh = std::make_shared<MeshAsset>();
    add_face(*mesh, {0.0F, 1.0F, 0.0F}, size / 2.0F, 0.0F);
    return mesh;
}

std::shared_ptr<const MeshAsset> cube_mesh(float size) {
    auto mesh = std::make_shared<MeshAsset>();
    constexpr std::array<std::array<float, 3>, 6> normals{
        {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
    for (const auto& n : normals) {
        add_face(*mesh, {n[0], n[1], n[2]}, size / 2.0F, 1.0F);
    }
    return mesh;
}

std::shared_ptr<const MeshAsset> box_mesh(float size_x, float size_y, float size_z) {
    auto mesh = std::make_shared<MeshAsset>(*cube_mesh(1.0F));
    for (auto& vertex : mesh->vertices) {
        vertex.position[0] *= size_x;
        vertex.position[1] *= size_y;
        vertex.position[2] *= size_z;
    }
    return mesh;
}

std::shared_ptr<const MeshAsset> sphere_mesh(float radius) {
    return round_mesh(0.0F, radius);
}

std::shared_ptr<const MeshAsset> capsule_mesh(float half_height, float radius) {
    return round_mesh(half_height, radius);
}

std::shared_ptr<const MaterialAsset> plain_material(float red, float green, float blue) {
    auto material = std::make_shared<MaterialAsset>();
    material->base_color = {engine_gpu::srgb_to_linear(red), engine_gpu::srgb_to_linear(green),
                            engine_gpu::srgb_to_linear(blue), 1.0F};
    material->metallic = 0.0F;
    material->roughness = 0.5F;
    return material;
}

}  // namespace retreat::engine_assets
