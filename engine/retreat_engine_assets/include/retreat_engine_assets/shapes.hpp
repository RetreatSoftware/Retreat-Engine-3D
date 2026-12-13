// The meshes and plain materials code makes without a file (the sandbox's ground and cube).
#pragma once

#include <memory>

#include "retreat_engine_assets/assets.hpp"

namespace retreat::engine_assets {

/// A square of side `size` in the XZ plane, facing +Y.
[[nodiscard]] std::shared_ptr<const MeshAsset> plane_mesh(float size);
/// A cube of side `size` around the origin.
[[nodiscard]] std::shared_ptr<const MeshAsset> cube_mesh(float size);
/// A box of the given full side lengths around the origin.
[[nodiscard]] std::shared_ptr<const MeshAsset> box_mesh(float size_x, float size_y, float size_z);
/// A sphere around the origin.
[[nodiscard]] std::shared_ptr<const MeshAsset> sphere_mesh(float radius);
/// An upright capsule around the origin; `half_height` is half the straight part.
[[nodiscard]] std::shared_ptr<const MeshAsset> capsule_mesh(float half_height, float radius);
/// A rough non-metal of an sRGB color (0-1).
[[nodiscard]] std::shared_ptr<const MaterialAsset> plain_material(float red, float green, float blue);

}  // namespace retreat::engine_assets
