# What the C++ Engine Sandbox adds on top of the engine (include/retreat_engine_sandbox/sandbox.hpp), and the one
# function that turns a `main()` into a sandbox executable, here or in another repository.
retreat_add_library(retreat_engine_sandbox
    src/boxes.cpp src/pickup.cpp src/sandbox.cpp src/stripes.cpp src/tally.cpp src/ui_demo.cpp src/ui_demo_items.cpp src/walker.cpp src/walker_combat.cpp src/walker_rocket.cpp)
target_link_libraries(retreat_engine_sandbox PUBLIC retreat_engine_platform
    PRIVATE retreat_engine_physics_app retreat_engine_ui retreat_engine_assets retreat_engine_gpu)
retreat_embed_material_shader(retreat_engine_sandbox retreat::sandbox stripes_shader_generated.hpp stripes
                              ../../sandbox/assets/shaders/stripes.wgsl)
set_property(GLOBAL PROPERTY RETREAT_ENGINE_SANDBOX_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/../../sandbox/assets")

# The GPU runtime, the assets beside the executable and the web page's link flags.
function(retreat_engine_sandbox_app target)
    target_link_libraries(${target} PRIVATE retreat_engine_sandbox)
    retreat_apply_options(${target})
    retreat_copy_gpu_runtime(${target})
    # The app reads `assets/` beside its executable (RETREAT_ASSET_ROOT overrides the folder holding it). The web build
    # copies the same folder (build_web_cpp.mjs).
    if(NOT EMSCRIPTEN)
        get_property(assets GLOBAL PROPERTY RETREAT_ENGINE_SANDBOX_ASSETS)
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
    retreat_add_test(retreat_engine_sandbox tests/sandbox_test.cpp)
endif()
