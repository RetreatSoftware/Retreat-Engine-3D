// Custom shader materials (Rust: shader_material.rs). An app registers each material once, under a short name;
// `shader.apply <entity> <name>` draws the entity and its mesh descendants with it.
//
// The shader file is WGSL: its `@group(2) @binding(0)` uniform and `fn material_color(in: VertexOutput) ->
// vec4<f32>` (linear color); the engine adds the rest (retreat_engine_render/shaders/material_prelude.wgsl). Build
// it with retreat_embed_shaders(... APPEND ${RETREAT_MATERIAL_APPEND}).
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_gpu/gpu_types.hpp"

namespace retreat::engine_assets {

struct ShaderMaterialDesc {
    /// The shader file in the assets folder; watched natively, so an edit is drawn without a restart.
    std::string path{};
    /// The same file, translated at build time (the function retreat_embed_shaders generates).
    engine_gpu::ShaderSource source{};
    /// The same file built for skinned meshes.
    engine_gpu::ShaderSource skinned{};
    /// The bytes of the material's uniform, in WGSL layout.
    std::vector<std::byte> uniforms{};
};

/// A `shader.apply` the script waits for.
struct AwaitedShader {
    std::string material{};
    /// `PendingCommandWork::epoch` when the wait began: after a timeout nobody waits any more.
    std::uint64_t epoch = 0;
};

/// A resource.
struct ShaderMaterialRegistry {  // NOLINT(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
    std::map<std::string, ShaderMaterialDesc> materials{};
    /// The renderer sets it: `shader.apply` then holds the script until the shader is compiled.
    bool draws = false;
    /// Materials applied and not yet reported compiled, one entry per held piece of script work.
    std::vector<AwaitedShader> awaiting{};
};

/// A name registered twice is a FatalError.
void register_shader_material(engine_api::App& app, const std::string& name, ShaderMaterialDesc desc);

}  // namespace retreat::engine_assets
