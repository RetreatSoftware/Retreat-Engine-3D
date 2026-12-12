# The graphics device: one validating `GpuDevice` over two thin backends, WebGPU (Dawn natively, emdawnwebgpu in the
# browser) and WebGL2 (browser), the shader build (tools/, cmake/shaders.cmake: WGSL is the only source), the WARP
# software adapter, pixel rules (mip chain, sRGB) and PNG encoding. No window and no game code here.
find_package(Dawn CONFIG REQUIRED)
find_package(Stb REQUIRED)
include(cmake/shaders.cmake)

set(third_party src/third_party/stb_image_write_impl.cpp)
set_source_files_properties(${third_party} PROPERTIES COMPILE_OPTIONS -w)
set(sources ${third_party} src/gpu_device.cpp src/image.cpp src/png.cpp src/webgpu_device.cpp)
if(EMSCRIPTEN)
    list(APPEND sources src/webgl2_device.cpp)
else()
    list(APPEND sources src/software_adapter.cpp src/webgl2_unavailable.cpp)
endif()
retreat_add_library(retreat_engine_gpu ${sources})
retreat_embed_shaders(retreat_engine_gpu NAMESPACE retreat::engine_gpu HEADER gpu_shaders_generated.hpp
                      SHADERS shaders/present.wgsl)
target_include_directories(retreat_engine_gpu PRIVATE src)
target_include_directories(retreat_engine_gpu SYSTEM PRIVATE "${Stb_INCLUDE_DIR}")
target_link_libraries(retreat_engine_gpu PUBLIC dawn::webgpu_dawn)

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
    set(gpu_tests tests/gpu_device_test.cpp tests/image_test.cpp)
    if(NOT EMSCRIPTEN)
        list(APPEND gpu_tests tests/gpu_webgpu_test.cpp)
    endif()
    retreat_add_test(retreat_engine_gpu ${gpu_tests})
    retreat_embed_shaders(retreat_engine_gpu_test NAMESPACE retreat::engine_gpu HEADER test_shaders_generated.hpp
                          SHADERS tests/shaders/test_top.wgsl tests/shaders/test_copy.wgsl)
    target_include_directories(retreat_engine_gpu_test PRIVATE src tests)
    retreat_copy_gpu_runtime(retreat_engine_gpu_test)
endif()
