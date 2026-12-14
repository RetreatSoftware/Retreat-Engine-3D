# The C++ Engine Sandbox executable (task E3): `retreat_sandbox`, run by the C++ verify lane
# (`scripts/verify/<stem>.cmds`) natively and, built for the web, by `scripts/web/build_web.mjs --cpp`.
add_executable(retreat_sandbox src/main.cpp src/tally.cpp src/walker.cpp src/walker_combat.cpp src/walker_rocket.cpp src/stripes.cpp src/ui_demo.cpp src/ui_demo_items.cpp src/boxes.cpp src/pickup.cpp)
target_link_libraries(retreat_sandbox PRIVATE retreat_engine_platform retreat_engine_physics_app retreat_engine_ui)
retreat_apply_options(retreat_sandbox)
retreat_embed_material_shader(retreat_sandbox retreat::sandbox stripes_shader_generated.hpp stripes
                              ../../sandbox/assets/shaders/stripes.wgsl)
target_link_libraries(retreat_sandbox PRIVATE retreat_engine_assets retreat_engine_gpu)
retreat_copy_gpu_runtime(retreat_sandbox)
# The app reads `assets/` beside its executable (RETREAT_ASSET_ROOT overrides the folder holding it). The web build
# copies the same folder (build_web_cpp.mjs).
if(NOT EMSCRIPTEN)
    # A target, not POST_BUILD: a changed asset is copied even when nothing relinks.
    add_custom_target(retreat_sandbox_assets ALL
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${CMAKE_CURRENT_SOURCE_DIR}/../../sandbox/assets"
                "$<TARGET_FILE_DIR:retreat_sandbox>/assets"
        VERBATIM)
    add_dependencies(retreat_sandbox retreat_sandbox_assets)
endif()
if(EMSCRIPTEN)
    # A page, not a node program (the other targets' tests run under node).
    target_link_options(retreat_sandbox PRIVATE -sENVIRONMENT=web -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2)
endif()
