# Throwaway transport spike (migration task N). Standalone project, so it adds nothing to the engine build.
# Build and measure with `node engine/spikes/net/spike.mjs`.
cmake_minimum_required(VERSION 3.30...4.1)
project(retreat_spike_net LANGUAGES CXX)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/retreat_targets.cmake)

if(EMSCRIPTEN)
    add_executable(spike_web src/web_client.cpp)
    retreat_apply_options(spike_web)
    target_link_options(spike_web PRIVATE -sENVIRONMENT=web "-sEXPORTED_RUNTIME_METHODS=HEAPU8")
else()
    find_package(LibDataChannel CONFIG REQUIRED)
    find_package(httplib CONFIG REQUIRED)
    foreach(name server client)
        add_executable(spike_${name} src/${name}.cpp)
        retreat_apply_options(spike_${name})
        # cl.exe-built dependencies and clang-cl pool equal string literals into one COMDAT; lld keeps the first
        # copy, which may be less aligned than clang assumes (movaps fault before main). /GF- keeps ours apart.
        target_compile_options(spike_${name} PRIVATE /GF-)
        target_link_libraries(spike_${name} PRIVATE LibDataChannel::LibDataChannel httplib::httplib winmm)
    endforeach()
endif()
