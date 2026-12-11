# The frame loop: real time and script time into fixed ticks. Runtime of the engine; modules do not link it.
retreat_add_library(retreat_engine_core src/app_runner.cpp)
target_link_libraries(retreat_engine_core PUBLIC retreat_engine_api)
if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_core tests/runner_test.cpp)
endif()
