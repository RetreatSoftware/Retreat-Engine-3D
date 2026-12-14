# The server and client network core (task N2; CLAUDE.md "C++ network core"): messages, server limits, input
# resend, the server and client systems, the net commands and the in-process harness.
retreat_add_library(retreat_engine_netcore
    src/messages.cpp src/state_delta.cpp src/replicated.cpp src/limits.cpp src/input_resend.cpp src/server.cpp src/client.cpp src/commands.cpp
    src/harness.cpp)
target_link_libraries(retreat_engine_netcore PUBLIC retreat_engine_net retreat_engine_api retreat_engine_core
    retreat_engine_physics_app)

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_netcore
        tests/limits_test.cpp tests/input_resend_test.cpp tests/join_test.cpp tests/identity_test.cpp
        tests/server_limits_test.cpp tests/reconnect_test.cpp
        tests/replication_test.cpp tests/net_state_test.cpp)
endif()
