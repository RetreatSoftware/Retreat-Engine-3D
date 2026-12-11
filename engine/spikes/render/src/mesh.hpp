// CPU meshes for the spike scene: interleaved position, normal, uv, as non-indexed triangles.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace retreat_spike_render {

struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
};

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
};

struct Mesh {
    std::vector<Vertex> vertices;
    Image base_color;
};

/// A unit cube centred on the origin, CCW from outside, with a checkerboard texture.
[[nodiscard]] Mesh make_cube();

/// The first mesh primitive of a binary glTF (Fox.glb: no skinning applied, flat normals computed),
/// scaled by `scale`. Empty vertices when the file cannot be read.
[[nodiscard]] Mesh load_glb_mesh(std::span<const std::byte> glb, float scale);

}  // namespace retreat_spike_render
