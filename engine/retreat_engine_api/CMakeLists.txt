# The contract: what a gameplay module sees of the engine core (App, World, resources, names, schedules,
# time). No GPU, window or platform code. EnTT is a public dependency (see world.hpp for why).
find_package(EnTT CONFIG REQUIRED)
retreat_add_library(retreat_engine_api
    src/app.cpp src/name.cpp src/resources.cpp src/schedule.cpp src/schedule_order.cpp src/time.cpp src/world.cpp)
target_link_libraries(retreat_engine_api PUBLIC EnTT::EnTT)
if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_api
        tests/world_test.cpp tests/names_test.cpp tests/resources_test.cpp tests/order_test.cpp
        tests/app_test.cpp tests/time_test.cpp)
endif()
