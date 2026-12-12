# Engine input: the events the platform pushes, actions, analog input, cursor capture and the `input.*` commands.
# No platform code (the SDL translation is in retreat_engine_platform). Task U3.
retreat_add_library(retreat_engine_input
    src/input.cpp src/key_commands.cpp src/analog_commands.cpp src/pointer_commands.cpp)
target_include_directories(retreat_engine_input PRIVATE src)
target_link_libraries(retreat_engine_input PUBLIC retreat_engine_core)
if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_input tests/input_actions_test.cpp tests/cursor_test.cpp)
endif()
