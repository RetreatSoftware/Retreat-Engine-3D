# Physics world data and the broad phase: shapes, bounds, body storage with a stable solve key, pair finding.
# The narrow phase (P2) and the solver (P3) are added behind BodyStore and find_pairs.
retreat_add_library(retreat_engine_physics
    src/body_store.cpp src/broad_phase.cpp src/physics_error.cpp src/shape.cpp src/static_set.cpp)
target_link_libraries(retreat_engine_physics PUBLIC retreat_coresdk_math)

# Broad-phase cost: run by hand (native-release / web-release), not a test.
add_executable(retreat_engine_physics_bench bench/bench.cpp)
target_link_libraries(retreat_engine_physics_bench PRIVATE retreat_engine_physics)
retreat_apply_options(retreat_engine_physics_bench)
if(EMSCRIPTEN)
    target_link_options(retreat_engine_physics_bench PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_physics
        tests/shape_test.cpp tests/body_store_test.cpp tests/broad_phase_test.cpp)
endif()
