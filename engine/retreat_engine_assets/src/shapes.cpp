#include "retreat_engine_assets/shapes.hpp"

#include <array>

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

std::shared_ptr<const MaterialAsset> plain_material(float red, float green, float blue) {
    auto material = std::make_shared<MaterialAsset>();
    material->base_color = {engine_gpu::srgb_to_linear(red), engine_gpu::srgb_to_linear(green),
                            engine_gpu::srgb_to_linear(blue), 1.0F};
    material->metallic = 0.0F;
    material->roughness = 0.5F;
    return material;
}

}  // namespace retreat::engine_assets
