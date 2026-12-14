# The physics world in the app: entities with a PhysicsBody, character stepping, casts, retirement, rollback
# snapshots, state.hash and the physics and navigation commands.
retreat_add_library(retreat_engine_physics_app
    src/casts.cpp src/commands.cpp src/lag_casts.cpp src/lifecycle.cpp src/pose_history.cpp src/query_commands.cpp src/snapshot.cpp src/step.cpp
    src/stepping.cpp)
target_link_libraries(retreat_engine_physics_app PUBLIC retreat_engine_core retreat_engine_physics retreat_engine_nav
    retreat_engine_assets)
if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_physics_app
        tests/commands_test.cpp tests/physics_app_test.cpp tests/stepping_test.cpp tests/rollback_test.cpp
        tests/pose_history_test.cpp)
endif()
