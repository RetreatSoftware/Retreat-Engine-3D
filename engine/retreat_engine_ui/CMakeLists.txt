# The UI toolkit's engine side (task U1): the `ui.*` commands, and drawing the contract's panels, HUD and themes with
# RmlUi on the engine's GpuDevice. No target-specific code.
find_package(RmlUi CONFIG REQUIRED)
find_package(Stb REQUIRED)

retreat_add_library(retreat_engine_ui
    src/images.cpp src/files.cpp src/view.cpp src/style.cpp src/render.cpp src/runtime.cpp src/commands.cpp src/grid_view.cpp src/grids.cpp src/extra_commands.cpp src/text_edit.cpp src/text_fields.cpp src/install.cpp)
retreat_embed_shaders(retreat_engine_ui NAMESPACE retreat::engine_ui HEADER ui_shaders_generated.hpp
                      SHADERS shaders/ui.wgsl)

# The built-in font (the Rust build's: Fira Mono, assets/font_license.txt) as a header of bytes.
set(font_header "${CMAKE_CURRENT_BINARY_DIR}/generated/default_font_generated.hpp")
file(READ assets/font.ttf font_hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," font_bytes "${font_hex}")
file(CONFIGURE OUTPUT "${font_header}" CONTENT
     "#pragma once\n#include <array>\n#include <cstdint>\nnamespace retreat::engine_ui {\ninline constexpr auto default_font = std::to_array<std::uint8_t>({@font_bytes@});\n}\n"
     @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/font.ttf")

target_include_directories(retreat_engine_ui PRIVATE src)
target_include_directories(retreat_engine_ui SYSTEM PRIVATE "${Stb_INCLUDE_DIR}")
target_link_libraries(retreat_engine_ui
    PUBLIC retreat_engine_core retreat_engine_render retreat_engine_input PRIVATE RmlUi::RmlUi)

if(RETREAT_ENGINE_BUILD_TESTS)
    set(ui_tests tests/images_test.cpp tests/commands_test.cpp tests/text_fields_test.cpp tests/grid_commands_test.cpp)
    if(NOT EMSCRIPTEN)
        find_package(glslang CONFIG REQUIRED)
        list(APPEND ui_tests tests/drawing_test.cpp) # needs a GPU adapter; node has none
    endif()
    retreat_add_test(retreat_engine_ui ${ui_tests})
    target_include_directories(retreat_engine_ui_test PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
    if(NOT EMSCRIPTEN)
        target_link_libraries(retreat_engine_ui_test PRIVATE glslang::glslang glslang::glslang-default-resource-limits)
        get_filename_component(ui_test_assets "${CMAKE_CURRENT_SOURCE_DIR}/../../sandbox/assets" ABSOLUTE)
        target_compile_definitions(retreat_engine_ui_test PRIVATE RETREAT_SANDBOX_ASSETS="${ui_test_assets}")
        retreat_copy_gpu_runtime(retreat_engine_ui_test)
    endif()
endif()
