# What the C++ Engine Sandbox adds on top of the engine (include/retreat_engine_sandbox/sandbox.hpp), and the one
# function that turns a `main()` into a sandbox executable, here or in another repository.
retreat_add_library(retreat_engine_sandbox
    src/boxes.cpp src/pickup.cpp src/sandbox.cpp src/stripes.cpp src/tally.cpp src/ui_demo.cpp src/ui_demo_items.cpp src/walker.cpp src/walker_combat.cpp src/walker_rocket.cpp)
target_link_libraries(retreat_engine_sandbox PUBLIC retreat_engine_platform
    PRIVATE retreat_engine_physics_app retreat_engine_ui retreat_engine_assets retreat_engine_gpu)
retreat_embed_material_shader(retreat_engine_sandbox retreat::sandbox stripes_shader_generated.hpp stripes
                              ../../sandbox/assets/shaders/stripes.wgsl)
set_property(GLOBAL PROPERTY RETREAT_ENGINE_SANDBOX_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/../../sandbox/assets")

# The sandbox's app: `retreat_engine_game_app` (platform library) with the sandbox library and its assets.
function(retreat_engine_sandbox_app target)
    target_link_libraries(${target} PRIVATE retreat_engine_sandbox)
    get_property(assets GLOBAL PROPERTY RETREAT_ENGINE_SANDBOX_ASSETS)
    retreat_engine_game_app(${target} "${assets}")
endfunction()

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_sandbox tests/sandbox_test.cpp)
endif()
