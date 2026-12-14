# The renderer core: the pass graph (render_graph.hpp), the frame the engine draws (renderer.hpp) and its proof scene.
# Target independent: it sees only the GpuDevice interface. Task R1.
find_package(glm CONFIG REQUIRED)

retreat_add_library(retreat_engine_render src/render_graph.cpp src/renderer.cpp src/test_scene.cpp
    src/mesh_scene.cpp src/lighting.cpp src/shadows.cpp)
retreat_embed_shaders(retreat_engine_render NAMESPACE retreat::engine_render HEADER render_shaders_generated.hpp
                      SHADERS shaders/mesh.wgsl shaders/shadow_depth.wgsl shaders/instanced.wgsl
                              scene_mesh=shaders/scene_mesh.wgsl+shaders/mesh_common.wgsl+shaders/static_vertex.wgsl
                              skinned_mesh=shaders/scene_mesh.wgsl+shaders/mesh_common.wgsl+shaders/skin.wgsl+shaders/skinned_vertex.wgsl
                              shadow_mesh=shaders/shadow_mesh.wgsl+shaders/static_shadow.wgsl
                              skinned_shadow_mesh=shaders/shadow_mesh.wgsl+shaders/skin.wgsl+shaders/skinned_shadow.wgsl)

# A material shader (retreat_engine_assets/shader_materials.hpp): `<name>_shader()` and `<name>_skinned_shader()`, the
# file first (so compiler line numbers are its own) and the engine's code appended.
set(RETREAT_MATERIAL_SHADERS "${CMAKE_CURRENT_SOURCE_DIR}/shaders" CACHE INTERNAL "What material shaders are built with")
function(retreat_embed_material_shader target namespace header name file)
    set(engine "${RETREAT_MATERIAL_SHADERS}")
    retreat_embed_shaders(${target} NAMESPACE ${namespace} HEADER ${header} SHADERS
        ${name}=${file}+${engine}/mesh_common.wgsl+${engine}/static_vertex.wgsl+${engine}/material_prelude.wgsl
        ${name}_skinned=${file}+${engine}/mesh_common.wgsl+${engine}/skin.wgsl+${engine}/skinned_vertex.wgsl+${engine}/material_prelude.wgsl)
endfunction()
retreat_embed_material_shader(retreat_engine_render retreat::engine_render material_shader_generated.hpp
                              material_plain shaders/material_plain.wgsl)

# The tonemapping LUT as a header (tools/gen_tonemap.mjs), made at configure time like the shaders.
set(tonemap_source "${CMAKE_CURRENT_SOURCE_DIR}/assets/tony_mc_mapface.ktx2")
set(tonemap_tool "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_tonemap.mjs")
find_program(RETREAT_NODE node REQUIRED)
execute_process(COMMAND "${RETREAT_NODE}" "${tonemap_tool}" "${tonemap_source}"
                        "${CMAKE_CURRENT_BINARY_DIR}/generated/tonemap_generated.hpp"
                COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${tonemap_source}" "${tonemap_tool}")
target_include_directories(retreat_engine_render PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(retreat_engine_render PUBLIC retreat_engine_gpu retreat_engine_assets PRIVATE glm::glm)

if(RETREAT_ENGINE_BUILD_TESTS)
    set(render_tests tests/render_graph_test.cpp tests/lighting_test.cpp)
    if(NOT EMSCRIPTEN)
        # Needs a GPU device and the reference GLSL compiler: native only (the browser checks cover the web).
        find_package(glslang CONFIG REQUIRED)
        list(APPEND render_tests tests/shader_compile_test.cpp)
    endif()
    retreat_add_test(retreat_engine_render ${render_tests})
    set(gpu_dir "${CMAKE_CURRENT_SOURCE_DIR}/../retreat_engine_gpu")
    target_include_directories(retreat_engine_render_test PRIVATE "${gpu_dir}/src" "${gpu_dir}/tests"
                               "${CMAKE_CURRENT_BINARY_DIR}/../retreat_engine_gpu/generated"
                               "${CMAKE_CURRENT_BINARY_DIR}/generated")
    if(NOT EMSCRIPTEN)
        target_link_libraries(retreat_engine_render_test PRIVATE glslang::glslang
                              glslang::glslang-default-resource-limits)
        retreat_copy_gpu_runtime(retreat_engine_render_test)
    endif()
endif()
