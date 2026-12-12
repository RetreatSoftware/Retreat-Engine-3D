# The graphics device: one `GpuDevice` interface over WebGPU (Dawn natively, emdawnwebgpu in the browser) and WebGL2
# (browser), the WARP software adapter, and PNG encoding of read-back pixels. Lifted from spike R by task E3; task R1
# builds the renderer on top. No window and no game code here.
find_package(Dawn CONFIG REQUIRED)
find_package(Stb REQUIRED)

set(third_party src/third_party/stb_image_write_impl.cpp)
set_source_files_properties(${third_party} PROPERTIES COMPILE_OPTIONS -w)
set(sources ${third_party} src/webgpu_device.cpp src/glsl_es300.cpp src/png.cpp)
if(EMSCRIPTEN)
    list(APPEND sources src/webgl2_device.cpp)
else()
    list(APPEND sources src/software_adapter.cpp src/webgl2_unavailable.cpp)
endif()
retreat_add_library(retreat_engine_gpu ${sources})
target_include_directories(retreat_engine_gpu PRIVATE src)
target_include_directories(retreat_engine_gpu SYSTEM PRIVATE "${Stb_INCLUDE_DIR}")
target_link_libraries(retreat_engine_gpu PUBLIC dawn::webgpu_dawn)

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_gpu tests/glsl_es300_test.cpp)
    target_include_directories(retreat_engine_gpu_test PRIVATE src)
endif()
