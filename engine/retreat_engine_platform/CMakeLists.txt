# The platform layer: `launch` (the one entry point of every app), the host that builds and runs an App, the render
# host, the `snapshot` command and the browser bridge. src/native.cpp and src/web.cpp are the
# only files with target-specific code; CMake compiles one of them. Task E3.
if(EMSCRIPTEN)
    set(target_source src/web.cpp src/web_network.cpp)
else()
    set(target_source src/native.cpp src/native_network.cpp)
endif()
retreat_add_library(retreat_engine_platform
    ${target_source} src/host.cpp src/render_host.cpp src/perf.cpp src/shader_host.cpp src/sdl_input.cpp src/snapshot.cpp)
target_include_directories(retreat_engine_platform PRIVATE src)
find_package(SDL3 CONFIG REQUIRED)
if(NOT EMSCRIPTEN)
    set(site_library retreat_engine_site)
endif()
target_link_libraries(retreat_engine_platform
    PUBLIC retreat_engine_core retreat_engine_gpu retreat_engine_render retreat_engine_netcore retreat_engine_input retreat_engine_ui retreat_engine_assets retreat_engine_animation retreat_engine_visuals PRIVATE retreat_engine_audio SDL3::SDL3 ${site_library})

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_platform tests/snapshot_name_test.cpp tests/host_test.cpp tests/sdl_input_test.cpp)
    if(NOT EMSCRIPTEN)
        # Needs a GPU device (WARP).
        target_sources(retreat_engine_platform_test PRIVATE tests/shader_host_test.cpp)
        target_include_directories(retreat_engine_platform_test PRIVATE
                                   "${CMAKE_CURRENT_BINARY_DIR}/../retreat_engine_render/generated")
    endif()
    target_include_directories(retreat_engine_platform_test PRIVATE src)
    target_link_libraries(retreat_engine_platform_test PRIVATE SDL3::SDL3)
    retreat_copy_gpu_runtime(retreat_engine_platform_test)
endif()
