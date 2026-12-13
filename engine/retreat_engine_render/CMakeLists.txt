# The renderer core: the pass graph (render_graph.hpp), the frame the engine draws (renderer.hpp) and its proof scene.
# Target independent: it sees only the GpuDevice interface. Task R1.
find_package(glm CONFIG REQUIRED)

retreat_add_library(retreat_engine_render src/render_graph.cpp src/renderer.cpp src/test_scene.cpp
    src/mesh_scene.cpp)
retreat_embed_shaders(retreat_engine_render NAMESPACE retreat::engine_render HEADER render_shaders_generated.hpp
                      SHADERS shaders/mesh.wgsl shaders/shadow_depth.wgsl shaders/instanced.wgsl
                              shaders/scene_mesh.wgsl)
target_link_libraries(retreat_engine_render PUBLIC retreat_engine_gpu retreat_engine_assets PRIVATE glm::glm)

if(RETREAT_ENGINE_BUILD_TESTS)
    set(render_tests tests/render_graph_test.cpp)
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
