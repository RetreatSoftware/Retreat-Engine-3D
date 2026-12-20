# The platform layer: `launch` (the one entry point of every app), the host that builds and runs an App, the render
# host, the `snapshot` command and the browser bridge. src/native.cpp and src/web.cpp are the
# only files with target-specific code; CMake compiles one of them. Task E3.
if(EMSCRIPTEN)
    set(target_source src/web.cpp src/web_network.cpp)
else()
    set(target_source src/native.cpp src/native_network.cpp src/bots.cpp src/crash_dump.cpp)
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
if(WIN32)
    target_link_libraries(retreat_engine_platform PRIVATE dbghelp)
endif()

# What every game executable needs (task F1, 2026-12-15; the sandbox app and the games Forge generates call it):
# `retreat_engine_game_app(<target> <assets folder>)` links the platform layer, applies the compile options, copies the GPU
# runtime and the assets beside the executable (the app reads `assets/` there; RETREAT_ASSET_ROOT overrides the folder
# holding it; the web build copies the same folder, build_web_cpp.mjs) and sets the web page's link flags.
function(retreat_engine_game_app target assets)
    target_link_libraries(${target} PRIVATE retreat_engine_platform)
    retreat_apply_options(${target})
    retreat_copy_gpu_runtime(${target})
    if(NOT EMSCRIPTEN)
        # A target, not POST_BUILD: a changed asset is copied even when nothing relinks.
        add_custom_target(${target}_assets ALL
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${assets}" "$<TARGET_FILE_DIR:${target}>/assets"
            VERBATIM)
        add_dependencies(${target} ${target}_assets)
    else()
        # A page, not a node program (the other targets' tests run under node).
        target_link_options(${target} PRIVATE -sENVIRONMENT=web -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2)
    endif()
endfunction()

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_platform tests/snapshot_name_test.cpp tests/host_test.cpp tests/sdl_input_test.cpp)
    # tests/crash_dump_test.cpp starts a child process (0.1-0.25 s): not built (CLAUDE.md, "Rules without a fast test").
    if(NOT EMSCRIPTEN)
        # Needs a GPU device (WARP).
        target_sources(retreat_engine_platform_test PRIVATE tests/shader_host_test.cpp tests/bots_test.cpp)
        target_include_directories(retreat_engine_platform_test PRIVATE
                                   "${CMAKE_CURRENT_BINARY_DIR}/../retreat_engine_render/generated"
                                   "${CMAKE_CURRENT_SOURCE_DIR}/../retreat_engine_gpu/src")
    endif()
    target_include_directories(retreat_engine_platform_test PRIVATE src)
    target_link_libraries(retreat_engine_platform_test PRIVATE SDL3::SDL3)
    retreat_copy_gpu_runtime(retreat_engine_platform_test)
endif()
