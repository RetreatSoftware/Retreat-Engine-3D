# The physics commands: a physics world in the app (stepped each tick) and the commands scripts drive it with.
# Task P5 (PhysicsBody) builds the entity side on the same resource.
retreat_add_library(retreat_engine_physics_cmd src/physics_commands.cpp)
target_link_libraries(retreat_engine_physics_cmd PUBLIC retreat_engine_core retreat_engine_physics)
if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_physics_cmd tests/commands_test.cpp)
endif()
