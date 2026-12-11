# Renderer spike (migration task R). Throwaway, lifted by task R1. See the engine CLAUDE.md,
# "C++ renderer".
find_package(Dawn CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_path(CGLTF_INCLUDE_DIR cgltf.h REQUIRED)

# The shaders as a header. The web build also translates them to GLSL with Tint, a host tool
# (vcpkg's `dawn[tint-tools]` host dependency). Written at configure time, not by a build rule, so the
# header exists for clang-tidy on a checkout that was configured but never built (`cpp.mjs tidy`).
set(generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(generated_header "${generated_dir}/shaders_generated.hpp")
set(tint_arguments "")
set(configure_inputs embed_shaders.cmake shaders/lit.wgsl shaders/stripes.wgsl)
if(EMSCRIPTEN)
    find_program(RETREAT_TINT tint HINTS "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/dawn"
                 NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    set(tint_arguments "-DTINT=${RETREAT_TINT}")
    list(APPEND configure_inputs "${RETREAT_TINT}")
endif()
file(MAKE_DIRECTORY "${generated_dir}")
execute_process(
    COMMAND ${CMAKE_COMMAND} "-DSHADER_DIR=${CMAKE_CURRENT_SOURCE_DIR}/shaders" "-DOUTPUT=${generated_header}.new"
            ${tint_arguments} -P "${CMAKE_CURRENT_SOURCE_DIR}/embed_shaders.cmake"
    COMMAND_ERROR_IS_FATAL ANY)
# Copied only when it changed, so a reconfigure does not recompile its users.
configure_file("${generated_header}.new" "${generated_header}" COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${configure_inputs})

set(third_party src/third_party/stb_and_cgltf.cpp)
set_source_files_properties(${third_party} PROPERTIES COMPILE_OPTIONS -w)
set(sources ${third_party} src/webgpu_device.cpp src/glsl_es300.cpp src/mesh.cpp src/png.cpp src/scene.cpp)
if(EMSCRIPTEN)
    list(APPEND sources src/webgl2_device.cpp)
else()
    list(APPEND sources src/software_adapter.cpp)
endif()
retreat_add_library(retreat_engine_spike_render ${sources})
target_include_directories(retreat_engine_spike_render PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
                           PRIVATE "${generated_dir}")
target_include_directories(retreat_engine_spike_render SYSTEM PRIVATE "${Stb_INCLUDE_DIR}" "${CGLTF_INCLUDE_DIR}")
target_link_libraries(retreat_engine_spike_render PUBLIC dawn::webgpu_dawn glm::glm)

set(fox_glb "${RETREAT_SOURCE_ROOT}/sandbox/assets/models/Fox.glb")
if(EMSCRIPTEN)
    add_executable(retreat_spike_render src/main_web.cpp)
    target_link_options(retreat_spike_render PRIVATE
        -sENVIRONMENT=web -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2 -lembind
        "--embed-file=${fox_glb}@/Fox.glb")
    set_target_properties(retreat_spike_render PROPERTIES LINK_DEPENDS "${fox_glb}")
    configure_file(web/index.html "${CMAKE_CURRENT_BINARY_DIR}/index.html" COPYONLY)
else()
    add_executable(retreat_spike_render src/main_native.cpp)
    target_compile_definitions(retreat_spike_render PRIVATE "RETREAT_SPIKE_FOX_GLB=\"${fox_glb}\"")
    target_link_libraries(retreat_spike_render PRIVATE SDL3::SDL3)
    # Dawn loads Microsoft's shader compiler for D3D12 at run time, from the executable's folder.
    foreach(dll dxcompiler.dll dxil.dll)
        add_custom_command(TARGET retreat_spike_render POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/${dll}" "$<TARGET_FILE_DIR:retreat_spike_render>"
            VERBATIM)
    endforeach()
endif()
target_link_libraries(retreat_spike_render PRIVATE retreat_engine_spike_render)
retreat_apply_options(retreat_spike_render)

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_spike_render tests/mesh_test.cpp tests/glsl_es300_test.cpp)
    target_compile_definitions(retreat_engine_spike_render_test PRIVATE "RETREAT_SPIKE_FOX_GLB=\"${fox_glb}\"")
endif()
