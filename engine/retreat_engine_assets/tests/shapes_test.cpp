// crystal_visual.rs: the_unit_shard_fits_a_unit_box_ends_in_one_tip_and_every_facet_faces_out. Plus the disc meshes.
#include "retreat_engine_assets/shapes.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

namespace retreat::engine_assets {
namespace {

using coresdk_math::Vec3;

Vec3 at(const MeshAsset& mesh, std::size_t index) {
    const auto& p = mesh.vertices[mesh.indices[index]].position;
    return {p[0], p[1], p[2]};
}

TEST(Shapes, TheUnitShardFitsAUnitBoxEndsInOneTipAndEveryFacetFacesOut) {
    const auto mesh = crystal_mesh();
    ASSERT_EQ(mesh->indices.size() % 3, 0U);
    float top = -1.0F;
    float bottom = 1.0F;
    std::size_t at_top = 0;
    for (std::size_t i = 0; i < mesh->indices.size(); ++i) {
        const Vec3 p = at(*mesh, i);
        EXPECT_LE(std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}), 0.5F + 1e-5F);
        top = std::max(top, p.y);
        bottom = std::min(bottom, p.y);
        at_top += p.y > 0.49F ? 1 : 0;
    }
    EXPECT_NEAR(top, 0.5F, 1e-5F);
    EXPECT_NEAR(bottom, -0.5F, 1e-5F);
    EXPECT_EQ(at_top, 6U) << "only the six tip facets reach the top: a point, not a flat top";
    for (std::size_t i = 0; i < mesh->indices.size(); i += 3) {
        const auto& n = mesh->vertices[mesh->indices[i]].normal;
        const Vec3 normal{n[0], n[1], n[2]};
        const Vec3 a = at(*mesh, i);
        const Vec3 b = at(*mesh, i + 1);
        const Vec3 c = at(*mesh, i + 2);
        EXPECT_GT(coresdk_math::dot(coresdk_math::cross(b - a, c - a), normal), 0.0F);
        const Vec3 centre = (a + b + c) * (1.0F / 3.0F);
        const Vec3 outward = centre.y < -0.49F ? Vec3{0.0F, -1.0F, 0.0F} : Vec3{centre.x, 0.0F, centre.z};
        EXPECT_GT(coresdk_math::dot(normal, outward), 0.0F);
    }
}

TEST(Shapes, ADiscAndARingFaceUpAndReachTheirRadii) {
    for (const float inner : {0.0F, 1.0F}) {
        const auto mesh = disc_mesh(2.0F, inner);
        for (std::size_t i = 0; i < mesh->indices.size(); i += 3) {
            const Vec3 a = at(*mesh, i);
            const Vec3 normal = coresdk_math::cross(at(*mesh, i + 1) - a, at(*mesh, i + 2) - a);
            EXPECT_GT(normal.y, 0.0F);
        }
        for (const auto& vertex : mesh->vertices) {
            const float out = std::hypot(vertex.position[0], vertex.position[2]);
            EXPECT_EQ(vertex.position[1], 0.0F);
            EXPECT_TRUE(std::abs(out - 2.0F) < 1e-5F || std::abs(out - inner) < 1e-5F) << out;
        }
    }
}

}  // namespace
}  // namespace retreat::engine_assets
