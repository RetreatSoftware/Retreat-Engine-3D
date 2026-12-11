# UI spike (migration task U). Throwaway, lifted by tasks U1 and U2. See the engine CLAUDE.md, "C++ UI".
# Needs spikes/render (its GpuDevice), added before this folder.
find_package(RmlUi CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)

set(generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(generated_header "${generated_dir}/ui_shaders_generated.hpp")
set(render_dir "${CMAKE_CURRENT_SOURCE_DIR}/../render")
set(tint_arguments "")
if(EMSCRIPTEN)
    find_program(RETREAT_TINT tint HINTS "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/dawn"
                 NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    set(tint_arguments "-DTINT=${RETREAT_TINT}")
endif()
file(MAKE_DIRECTORY "${generated_dir}")
execute_process(
    COMMAND ${CMAKE_COMMAND} "-DSHADER_DIR=${CMAKE_CURRENT_SOURCE_DIR}/shaders" "-DOUTPUT=${generated_header}.new"
            -DNAMES=ui ${tint_arguments} -P "${render_dir}/embed_shaders.cmake"
    COMMAND_ERROR_IS_FATAL ANY)
configure_file("${generated_header}.new" "${generated_header}" COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS shaders/ui.wgsl)

# The pure rules (no RmlUi, no GPU), which the tests cover.
retreat_add_library(retreat_engine_spike_ui_rules src/commands.cpp src/grid.cpp src/layout.cpp src/ui_model.cpp)
target_include_directories(retreat_engine_spike_ui_rules PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

retreat_add_library(retreat_engine_spike_ui src/app.cpp src/demo.cpp src/render_interface.cpp)
target_include_directories(retreat_engine_spike_ui PRIVATE "${generated_dir}")
find_package(Stb REQUIRED)
target_include_directories(retreat_engine_spike_ui SYSTEM PRIVATE "${Stb_INCLUDE_DIR}")
target_link_libraries(retreat_engine_spike_ui PUBLIC retreat_engine_spike_ui_rules retreat_engine_spike_render
                      RmlUi::RmlUi SDL3::SDL3)

set(assets "${RETREAT_SOURCE_ROOT}/sandbox/assets")
set(theme "${CMAKE_CURRENT_SOURCE_DIR}/assets/theme.rcss")
if(EMSCRIPTEN)
    add_executable(retreat_spike_ui src/main_web.cpp)
    target_link_options(retreat_spike_ui PRIVATE
        -sENVIRONMENT=web -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2 -lembind
        "--embed-file=${assets}/fonts@/assets/fonts" "--embed-file=${assets}/ui@/assets/ui"
        "--embed-file=${theme}@/theme/theme.rcss")
    set_target_properties(retreat_spike_ui PROPERTIES LINK_DEPENDS "${theme}")
    configure_file(web/index.html "${CMAKE_CURRENT_BINARY_DIR}/index.html" COPYONLY)
    add_executable(retreat_spike_ui_baseline src/main_baseline.cpp)
    target_link_options(retreat_spike_ui_baseline PRIVATE
        -sENVIRONMENT=web -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2)
    target_link_libraries(retreat_spike_ui_baseline PRIVATE retreat_engine_spike_render SDL3::SDL3)
    retreat_apply_options(retreat_spike_ui_baseline)
else()
    add_executable(retreat_spike_ui src/main_native.cpp)
    target_compile_definitions(retreat_spike_ui PRIVATE "RETREAT_SPIKE_ASSETS=\"${assets}\""
                               "RETREAT_SPIKE_THEME=\"${theme}\"")
    foreach(dll dxcompiler.dll dxil.dll)
        add_custom_command(TARGET retreat_spike_ui POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/${dll}" "$<TARGET_FILE_DIR:retreat_spike_ui>"
            VERBATIM)
    endforeach()
endif()
target_link_libraries(retreat_spike_ui PRIVATE retreat_engine_spike_ui)
retreat_apply_options(retreat_spike_ui)

# A cl.exe-built dependency with clang-cl objects can crash before main over pooled strings
# (found by task N); /GF- avoids it.
if(NOT EMSCRIPTEN)
    # Every clang-cl object in the executable, because lld-link pools strings across all of them.
    foreach(target retreat_engine_spike_render retreat_engine_spike_ui_rules retreat_engine_spike_ui retreat_spike_ui)
        target_compile_options(${target} PRIVATE /GF-)
    endforeach()
endif()

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_spike_ui_rules tests/grid_test.cpp tests/layout_test.cpp)
endif()
