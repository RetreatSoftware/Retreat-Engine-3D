# The server and client network core (task N2; CLAUDE.md "C++ network core"): messages, server limits, input
# resend, the server and client systems, the net commands and the in-process harness.
retreat_add_library(retreat_engine_netcore
    src/messages.cpp src/quantize.cpp src/interest_grid.cpp src/state_delta.cpp src/replicated.cpp src/limits.cpp src/input_resend.cpp src/server.cpp src/client.cpp src/commands.cpp src/tick_pacing.cpp src/tick_time.cpp
    src/harness.cpp)
target_link_libraries(retreat_engine_netcore PUBLIC retreat_engine_net retreat_engine_api retreat_engine_core
    retreat_engine_physics_app)

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_netcore
        tests/limits_test.cpp tests/input_resend_test.cpp tests/join_test.cpp tests/identity_test.cpp
        tests/server_limits_test.cpp tests/reconnect_test.cpp
        tests/replication_test.cpp tests/net_state_test.cpp tests/golden_test.cpp
        tests/state_delta_test.cpp tests/interest_test.cpp tests/tick_pacing_test.cpp tests/pacing_test.cpp
        tests/lag_test.cpp tests/latency_test.cpp tests/frames_test.cpp tests/motion_test.cpp)
    find_package(nlohmann_json CONFIG REQUIRED)
    target_link_libraries(retreat_engine_netcore_test PRIVATE nlohmann_json::nlohmann_json retreat_engine_input)
    # Golden files captured from the frozen Rust build (task G). The wasm test has no access to the repository's
    # files, so they are embedded in the program.
    foreach(golden quantization interest tick_pacing)
        get_filename_component(golden_file
            "${CMAKE_CURRENT_SOURCE_DIR}/../../migration/reference/values/${golden}.json" ABSOLUTE)
        string(TOUPPER "${golden}" golden_name)
        if(EMSCRIPTEN)
            target_link_options(retreat_engine_netcore_test PRIVATE "--embed-file=${golden_file}@/${golden}.json")
            set_property(TARGET retreat_engine_netcore_test APPEND PROPERTY LINK_DEPENDS "${golden_file}")
            target_compile_definitions(retreat_engine_netcore_test PRIVATE
                RETREAT_${golden_name}_GOLDEN="/${golden}.json")
        else()
            target_compile_definitions(retreat_engine_netcore_test PRIVATE
                RETREAT_${golden_name}_GOLDEN="${golden_file}")
        endif()
    endforeach()
endif()
