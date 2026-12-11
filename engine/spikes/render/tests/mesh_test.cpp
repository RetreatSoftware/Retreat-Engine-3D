#include "mesh.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <fstream>
#include <iterator>
#include <string>

namespace {

using retreat_spike_render::Mesh;
using retreat_spike_render::Vertex;

/// Dot of the stored normal with the one the winding implies: positive when CCW seen from outside.
float facing(const Mesh& mesh, std::size_t first) {
    const Vertex& a = mesh.vertices[first];
    const Vertex& b = mesh.vertices[first + 1];
    const Vertex& c = mesh.vertices[first + 2];
    std::array<float, 3> u{};
    std::array<float, 3> v{};
    for (std::size_t i = 0; i < 3; ++i) {
        u[i] = b.position[i] - a.position[i];
        v[i] = c.position[i] - a.position[i];
    }
    return (u[1] * v[2] - u[2] * v[1]) * a.normal[0] + (u[2] * v[0] - u[0] * v[2]) * a.normal[1] +
           (u[0] * v[1] - u[1] * v[0]) * a.normal[2];
}

TEST(SpikeMesh, CubeTrianglesFaceOutwards) {
    const Mesh cube = retreat_spike_render::make_cube();
    ASSERT_EQ(cube.vertices.size(), 36U);
    for (std::size_t first = 0; first < cube.vertices.size(); first += 3) {
        const Vertex& a = cube.vertices[first];
        EXPECT_GT(facing(cube, first), 0.0F) << first;
        // The normal points away from the centre.
        EXPECT_GT(a.position[0] * a.normal[0] + a.position[1] * a.normal[1] + a.position[2] * a.normal[2], 0.0F);
    }
}

#ifndef __EMSCRIPTEN__  // node has no access to the file
TEST(SpikeMesh, FoxLoadsWithItsTexture) {
    std::ifstream file(RETREAT_SPIKE_FOX_GLB, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const Mesh fox = retreat_spike_render::load_glb_mesh(std::as_bytes(std::span<const char>(text)), 0.01F);
    EXPECT_EQ(fox.vertices.size(), 1728U);
    EXPECT_GT(fox.base_color.width, 0U);
    EXPECT_EQ(fox.base_color.rgba.size(), static_cast<std::size_t>(fox.base_color.width) * fox.base_color.height * 4);
}
#endif

TEST(SpikeMesh, RejectsBytesThatAreNotAGlb) {
    const std::string text = "not a model";
    EXPECT_TRUE(retreat_spike_render::load_glb_mesh(std::as_bytes(std::span<const char>(text)), 1.0F).vertices.empty());
}

}  // namespace
