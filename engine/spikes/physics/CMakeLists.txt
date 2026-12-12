# Physics spike (CPP_MIGRATION_TASKS.md, task P). Throwaway; decisions are in CLAUDE.md "C++ physics".
retreat_add_library(retreat_engine_physics_spike
    src/math.cpp
    src/segment.cpp
    src/collide.cpp
    src/collide_box_box.cpp
    src/collide_round.cpp
    src/world.cpp
    src/solve.cpp
    src/character.cpp
    src/hash.cpp
    src/scenes.cpp)

# Step cost: run by hand (native-release / web-release), not a test.
add_executable(retreat_engine_physics_spike_bench bench/bench.cpp)
target_link_libraries(retreat_engine_physics_spike_bench PRIVATE retreat_engine_physics_spike)
retreat_apply_options(retreat_engine_physics_spike_bench)
if(EMSCRIPTEN)
    target_link_options(retreat_engine_physics_spike_bench PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

# The library's narrow phase (task P2) against the spike's contact counts: run by hand on a release preset.
add_executable(retreat_engine_physics_compare bench/compare.cpp)
target_link_libraries(retreat_engine_physics_compare PRIVATE retreat_engine_physics_spike retreat_engine_physics)
retreat_apply_options(retreat_engine_physics_compare)
if(EMSCRIPTEN)
    target_link_options(retreat_engine_physics_compare PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_physics_spike
        tests/math_test.cpp
        tests/collision_test.cpp
        tests/world_test.cpp
        tests/character_test.cpp)
endif()
