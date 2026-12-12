cmake_minimum_required(VERSION 3.30...4.1)
project(retreat_engine LANGUAGES CXX)

# Off when a game or another repository fetches the engine, so it does not build the engine's tests.
option(RETREAT_ENGINE_BUILD_TESTS "Build the engine's test executables" ${PROJECT_IS_TOP_LEVEL})
option(RETREAT_SANITIZE "Build with AddressSanitizer and UBSan (native only)" OFF)

include(retreat_deps.cmake)

if(RETREAT_ENGINE_BUILD_TESTS)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)
endif()

add_subdirectory(retreat_engine_probe)
add_subdirectory(retreat_engine_api)
add_subdirectory(retreat_engine_store)
add_subdirectory(retreat_engine_core)
add_subdirectory(retreat_engine_input)
add_subdirectory(retreat_engine_nav)
add_subdirectory(retreat_engine_net)
add_subdirectory(retreat_engine_netcore)
add_subdirectory(retreat_engine_physics)
add_subdirectory(retreat_engine_physics_cmd)
add_subdirectory(retreat_engine_gpu)
add_subdirectory(retreat_engine_render)
add_subdirectory(retreat_engine_platform)
add_subdirectory(sandbox)
add_subdirectory(spikes/physics)
# Spikes are for this repository only, never for a game that fetches the engine.
if(PROJECT_IS_TOP_LEVEL)
    add_subdirectory(spikes/render)
    add_subdirectory(spikes/ui)
endif()
