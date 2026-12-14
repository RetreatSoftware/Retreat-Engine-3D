#include "retreat_engine_assets/shapes.hpp"

#include <algorithm>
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

std::shared_ptr<const MeshAsset> disc_mesh(float radius, float inner_radius) {
    constexpr std::uint32_t segments = 32;  // Bevy's Circle and Annulus
    auto mesh = std::make_shared<MeshAsset>();
    const bool ring = inner_radius > 0.0F;
    const auto add = [&mesh](float x, float z) {
        mesh->vertices.push_back(
            {.position = {x, 0.0F, z}, .normal = {0.0F, 1.0F, 0.0F}, .uv = {}, .color = {1.0F, 1.0F, 1.0F, 1.0F}});
    };
    if (!ring) {
        add(0.0F, 0.0F);
    }
    for (std::uint32_t i = 0; i < segments; ++i) {
        const float angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / segments;
        const float x = std::cos(angle);
        const float z = -std::sin(angle);  // counterclockwise seen from above
        add(x * radius, z * radius);
        if (ring) {
            add(x * inner_radius, z * inner_radius);
        }
    }
    for (std::uint32_t i = 0; i < segments; ++i) {
        const std::uint32_t next = (i + 1) % segments;
        if (ring) {
            for (const std::uint32_t index : {i * 2, next * 2, next * 2 + 1, i * 2, next * 2 + 1, i * 2 + 1}) {
                mesh->indices.push_back(index);
            }
        } else {
            for (const std::uint32_t index : {0U, i + 1, next + 1}) {
                mesh->indices.push_back(index);
            }
        }
    }
    return mesh;
}

std::shared_ptr<const MeshAsset> crystal_mesh() {
    // How far out each of the six corners sits, uneven on purpose, so the facets catch the light differently.
    constexpr std::array<float, 6> reach{1.0F, 0.84F, 0.96F, 0.8F, 1.0F, 0.88F};
    constexpr float base_share = 0.82F;  // the base ring's width as a share of the shoulder ring's
    constexpr float shoulder_y = 0.12F;  // where the straight sides end and the tip starts
    const Vec3 tip{0.05F, 0.5F, -0.04F};
    const auto corner = [&reach](std::size_t i, float y, float share) {
        const float angle = static_cast<float>(i) * 2.0F * std::numbers::pi_v<float> / 6.0F;
        const float out = 0.5F * share * reach[i];
        return Vec3{std::cos(angle) * out, y, std::sin(angle) * out};
    };
    auto mesh = std::make_shared<MeshAsset>();
    const auto triangle = [&mesh](Vec3 a, Vec3 b, Vec3 c) {
        const Vec3 centre = (a + b + c) * (1.0F / 3.0F);
        // Out of the shard: away from its axis, and down for the bottom cap.
        const Vec3 inside{0.0F, std::clamp(centre.y, -0.45F, 0.45F), 0.0F};
        Vec3 normal = coresdk_math::normalize_or(coresdk_math::cross(b - a, c - a), {0.0F, 1.0F, 0.0F});
        if (coresdk_math::dot(normal, centre - inside) < 0.0F) {
            std::swap(b, c);
            normal = -normal;
        }
        for (const Vec3 point : {a, b, c}) {
            mesh->indices.push_back(static_cast<std::uint32_t>(mesh->vertices.size()));
            mesh->vertices.push_back({.position = {point.x, point.y, point.z},
                                      .normal = {normal.x, normal.y, normal.z},
                                      .uv = {},
                                      .color = {1.0F, 1.0F, 1.0F, 1.0F}});
        }
    };
    for (std::size_t i = 0; i < 6; ++i) {
        const std::size_t next = (i + 1) % 6;
        const Vec3 base = corner(i, -0.5F, base_share);
        const Vec3 base_next = corner(next, -0.5F, base_share);
        const Vec3 shoulder = corner(i, shoulder_y, 1.0F);
        const Vec3 shoulder_next = corner(next, shoulder_y, 1.0F);
        triangle(base, base_next, shoulder_next);
        triangle(base, shoulder_next, shoulder);
        triangle(shoulder, shoulder_next, tip);
        triangle(base_next, base, {0.0F, -0.5F, 0.0F});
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
