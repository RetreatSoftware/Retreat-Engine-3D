# Physics world data and the broad phase: shapes, bounds, body storage with a stable solve key, pair finding.
# Narrow phase and contact cache (P2); solver, sleeping and the world step (P3, `world.hpp`).
retreat_add_library(retreat_engine_physics
    src/body_store.cpp src/broad_phase.cpp src/cast_shapes.cpp src/collide_box_box.cpp src/collide_round.cpp src/contact_cache.cpp
    src/internal_faces.cpp src/islands.cpp src/mass.cpp src/narrow_phase.cpp src/physics_error.cpp src/query.cpp src/segment.cpp
    src/shape.cpp src/solver.cpp src/state_hash.cpp src/static_set.cpp src/world.cpp)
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
        tests/shape_test.cpp tests/body_store_test.cpp tests/broad_phase_test.cpp
        tests/narrow_phase_test.cpp tests/contact_cache_test.cpp tests/seam_test.cpp
        tests/world_test.cpp tests/world_state_test.cpp
        tests/query_test.cpp tests/ccd_test.cpp tests/static_state_test.cpp)
endif()
