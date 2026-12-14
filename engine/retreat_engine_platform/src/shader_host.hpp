// Material shaders in the running app: defines the registered ones on the renderer, ends the script's wait for
// `shader.apply`, reads a changed shader file again and reports one that does not compile.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>

#include "retreat_engine_api/world.hpp"
#include "retreat_engine_assets/hot_reload.hpp"
#include "retreat_engine_assets/shader_materials.hpp"
#include "retreat_engine_render/mesh_scene.hpp"

namespace retreat::engine_platform {

/// A resource.
struct ShaderWatch {  // NOLINT(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
    engine_assets::FileStamps stamps;
    std::uint32_t frame = 0;
    /// Materials whose file was read once.
    std::set<std::string> read{};
    /// The last failure reported for a material, so each is told once.
    std::map<std::string, std::string> reported{};
    /// The lines of each material's own file, to tell its errors from the appended half's.
    std::map<std::string, std::size_t> lines{};
};

/// Defines on `meshes` every registered material it does not know yet.
void define_shaders(engine_api::World& world, engine_render::MeshScene& meshes);
/// Once a frame.
void update_shaders(engine_api::World& world, engine_render::MeshScene& meshes);
/// The time material shaders see: the fixed clock, so pictures under a script repeat; wraps every hour.
[[nodiscard]] float shader_seconds(engine_api::World& world);

/// The error of a material that does not compile: the file and line of each problem and what to do.
[[nodiscard]] std::string shader_failure(const std::string& path, std::size_t file_lines, const std::string& message);

}  // namespace retreat::engine_platform
