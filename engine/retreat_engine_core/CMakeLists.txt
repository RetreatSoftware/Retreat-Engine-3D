# The frame loop (real time and script time into fixed ticks) and the engine's command runtime: script runner,
# pending work, launch options, built-in commands. Runtime of the engine; modules do not link it.
retreat_add_library(retreat_engine_core
    src/app_exit.cpp src/app_runner.cpp src/asset_paths.cpp src/builtin_commands.cpp src/command_dispatch.cpp src/command_script.cpp
    src/engine_install.cpp src/engine_log.cpp src/platform_install.cpp
    src/launch_options.cpp src/pending_work.cpp src/script_constructs.cpp
    src/script_driver.cpp src/script_status.cpp src/store_install.cpp
    src/view_commands.cpp src/render_smoothing.cpp src/motion_record.cpp)
target_link_libraries(retreat_engine_core PUBLIC retreat_engine_api retreat_engine_store)
# See platform_traits.hpp: the one target fact, as a definition instead of an #ifdef in a header.
if(EMSCRIPTEN)
    target_compile_definitions(retreat_engine_core PUBLIC RETREAT_PLATFORM_IS_WEB=1)
else()
    target_compile_definitions(retreat_engine_core PUBLIC RETREAT_PLATFORM_IS_WEB=0)
endif()
if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_core
        tests/frame_times_test.cpp tests/runner_test.cpp tests/command_script_test.cpp tests/script_constructs_test.cpp
        tests/script_timing_test.cpp tests/pending_work_test.cpp tests/launch_options_test.cpp
        tests/builtin_commands_test.cpp tests/script_status_test.cpp tests/store_commands_test.cpp
        tests/once_queue_test.cpp tests/asset_paths_test.cpp
        tests/view_test.cpp tests/motion_record_test.cpp)
    # A test script the runner reads from disk; under wasm it is embedded in the program.
    get_filename_component(scripts_dir "${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts" ABSOLUTE)
    if(EMSCRIPTEN)
        target_link_options(retreat_engine_core_test PRIVATE "--embed-file=${scripts_dir}@/scripts")
        target_compile_definitions(retreat_engine_core_test PRIVATE RETREAT_TEST_SCRIPTS_DIR="/scripts")
    else()
        target_compile_definitions(retreat_engine_core_test PRIVATE RETREAT_TEST_SCRIPTS_DIR="${scripts_dir}")
    endif()
endif()
