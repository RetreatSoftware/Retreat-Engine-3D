# The platform layer: `launch` (the one entry point of every app), the host that builds and runs an App, the frame
# renderer for snapshots, the `snapshot` command and the browser bridge. src/native.cpp and src/web.cpp are the
# only files with target-specific code; CMake compiles one of them. Task E3.
find_package(glm CONFIG REQUIRED)

# The test cube's shader as a header, with its GLSL translation for the web build (Tint is a host tool: vcpkg's
# `dawn[tint-tools]` host dependency). Written at configure time so the header exists for clang-tidy on a checkout
# that was configured but never built.
set(generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(generated_header "${generated_dir}/shaders_generated.hpp")
set(tint_arguments "")
set(configure_inputs embed_shaders.cmake shaders/test_mesh.wgsl)
if(EMSCRIPTEN)
    find_program(RETREAT_TINT tint HINTS "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/dawn"
                 NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    set(tint_arguments "-DTINT=${RETREAT_TINT}")
    list(APPEND configure_inputs "${RETREAT_TINT}")
endif()
file(MAKE_DIRECTORY "${generated_dir}")
execute_process(
    COMMAND ${CMAKE_COMMAND} "-DSHADER_DIR=${CMAKE_CURRENT_SOURCE_DIR}/shaders" "-DOUTPUT=${generated_header}.new"
            "-DNAMES=test_mesh" ${tint_arguments} -P "${CMAKE_CURRENT_SOURCE_DIR}/embed_shaders.cmake"
    COMMAND_ERROR_IS_FATAL ANY)
# Copied only when it changed, so a reconfigure does not recompile its users.
configure_file("${generated_header}.new" "${generated_header}" COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${configure_inputs})

if(EMSCRIPTEN)
    set(target_source src/web.cpp)
else()
    set(target_source src/native.cpp)
endif()
retreat_add_library(retreat_engine_platform
    ${target_source} src/frame_renderer.cpp src/host.cpp src/render_host.cpp src/snapshot.cpp)
target_include_directories(retreat_engine_platform PRIVATE src "${generated_dir}")
target_link_libraries(retreat_engine_platform PUBLIC retreat_engine_core retreat_engine_gpu PRIVATE glm::glm)
if(NOT EMSCRIPTEN)
    find_package(SDL3 CONFIG REQUIRED)
    target_link_libraries(retreat_engine_platform PRIVATE SDL3::SDL3)
endif()

# Dawn loads Microsoft's shader compiler for D3D12 at run time, from the executable's folder: every native
# executable that creates a GPU device calls this.
function(retreat_copy_gpu_runtime target)
    if(NOT EMSCRIPTEN)
        foreach(dll dxcompiler.dll dxil.dll)
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/${dll}" "$<TARGET_FILE_DIR:${target}>"
                VERBATIM)
        endforeach()
    endif()
endfunction()

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_platform tests/snapshot_name_test.cpp tests/host_test.cpp)
    target_include_directories(retreat_engine_platform_test PRIVATE src)
    retreat_copy_gpu_runtime(retreat_engine_platform_test)
endif()
