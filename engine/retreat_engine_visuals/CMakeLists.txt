# Visuals (task R6): draws the contract's shape visuals, colors, glow, hit flash, motion and one-shot effects as mesh
# entities, and the `visual.*` / `effect.*` commands. No GPU objects and no platform code.
retreat_add_library(retreat_engine_visuals src/install.cpp src/commands.cpp src/shapes.cpp src/looks.cpp src/effects.cpp)
target_include_directories(retreat_engine_visuals PRIVATE src)
target_link_libraries(retreat_engine_visuals PUBLIC retreat_engine_assets retreat_engine_core)

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_visuals tests/visuals_test.cpp)
    retreat_copy_gpu_runtime(retreat_engine_visuals_test)
endif()
