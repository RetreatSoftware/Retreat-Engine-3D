# The platform layer: `launch` (the one entry point of every app), the host that builds and runs an App, the render
# host, the `snapshot` command and the browser bridge. src/native.cpp and src/web.cpp are the
# only files with target-specific code; CMake compiles one of them. Task E3.
if(EMSCRIPTEN)
    set(target_source src/web.cpp src/web_network.cpp)
else()
    set(target_source src/native.cpp src/native_network.cpp)
endif()
retreat_add_library(retreat_engine_platform
    ${target_source} src/host.cpp src/render_host.cpp src/snapshot.cpp)
target_include_directories(retreat_engine_platform PRIVATE src)
target_link_libraries(retreat_engine_platform PUBLIC retreat_engine_core retreat_engine_gpu retreat_engine_render retreat_engine_netcore)
if(NOT EMSCRIPTEN)
    find_package(SDL3 CONFIG REQUIRED)
    target_link_libraries(retreat_engine_platform PRIVATE SDL3::SDL3)
endif()

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_platform tests/snapshot_name_test.cpp tests/host_test.cpp)
    target_include_directories(retreat_engine_platform_test PRIVATE src)
    retreat_copy_gpu_runtime(retreat_engine_platform_test)
endif()
