# The contract: what a gameplay module sees of the engine core (App, World, resources, names, schedules,
# time) and of the command layer (registry, arguments, errors, the simulation RNG). No GPU, window or platform
# code. EnTT is a public dependency (see world.hpp for why).
find_package(EnTT CONFIG REQUIRED)
retreat_add_library(retreat_engine_api
    src/app.cpp src/name.cpp src/resources.cpp src/schedule.cpp src/schedule_order.cpp src/time.cpp src/world.cpp src/byte_io.cpp
    src/command_args.cpp src/command_error.cpp src/command_line.cpp src/command_names.cpp src/command_parse.cpp src/command_registry.cpp
    src/physics_contract.cpp src/rollback.cpp src/simulation_rng.cpp src/sound.cpp src/net.cpp src/input_key.cpp src/input_actions.cpp src/analog_input.cpp
    src/platform_link.cpp src/ui_panel.cpp src/ui_grid.cpp src/ui_hud.cpp src/ui_theme.cpp src/transform.cpp
    src/game_camera.cpp src/animation_playback.cpp src/net_state.cpp src/predicted_spawn.cpp src/net_interest.cpp
    src/art_zones.cpp src/visuals.cpp)
target_link_libraries(retreat_engine_api PUBLIC EnTT::EnTT retreat_coresdk_rng retreat_coresdk_math)
# The API version: one line in engine_api_version.txt (Retreat-Forge reads the file itself), written into a header.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/engine_api_version.txt" RETREAT_ENGINE_API_VERSION LIMIT_COUNT 1)
if(NOT RETREAT_ENGINE_API_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "engine_api_version.txt must hold one line <major>.<minor>.<patch>, got '${RETREAT_ENGINE_API_VERSION}'")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine_api_version.txt")
configure_file(version.hpp.in "${CMAKE_CURRENT_BINARY_DIR}/generated/retreat_engine_api/version.hpp" @ONLY)
target_include_directories(retreat_engine_api PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated")
if(RETREAT_ENGINE_BUILD_TESTS)
    find_package(nlohmann_json CONFIG REQUIRED)
    retreat_add_test(retreat_engine_api
        tests/world_test.cpp tests/drawn_test.cpp tests/names_test.cpp tests/resources_test.cpp tests/order_test.cpp
        tests/app_test.cpp tests/time_test.cpp tests/transform_test.cpp
        tests/command_line_test.cpp tests/command_args_test.cpp tests/command_registry_test.cpp
        tests/simulation_rng_test.cpp tests/sound_test.cpp tests/net_test.cpp tests/input_contract_test.cpp
        tests/ui_golden_test.cpp tests/ui_grid_test.cpp tests/ui_rules_test.cpp tests/visuals_test.cpp
        tests/net_state_test.cpp tests/version_test.cpp)
    target_link_libraries(retreat_engine_api_test PRIVATE nlohmann_json::nlohmann_json)
    # Golden files captured from the frozen Rust build (task G); the tests name them.
    set(golden_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../migration/reference/values")
    get_filename_component(command_errors_golden "${golden_dir}/command_errors.json" ABSOLUTE)
    get_filename_component(derived_streams_golden "${golden_dir}/derived_streams.json" ABSOLUTE)
    set(ui_goldens panel_layout panel_stacking hud_layout grid_layout)
    foreach(name IN LISTS ui_goldens)
        get_filename_component(golden "${golden_dir}/${name}.json" ABSOLUTE)
        string(TOUPPER "${name}" upper)
        if(EMSCRIPTEN)
            target_link_options(retreat_engine_api_test PRIVATE "--embed-file=${golden}@/${name}.json")
            set_property(TARGET retreat_engine_api_test APPEND PROPERTY LINK_DEPENDS "${golden}")
            set(golden "/${name}.json")
        endif()
        target_compile_definitions(retreat_engine_api_test PRIVATE "RETREAT_${upper}_GOLDEN=\"${golden}\"")
    endforeach()
    if(EMSCRIPTEN)
        # The wasm test has no access to the repository's files: the golden files are embedded in the program.
        target_link_options(retreat_engine_api_test PRIVATE
            "--embed-file=${command_errors_golden}@/command_errors.json"
            "--embed-file=${derived_streams_golden}@/derived_streams.json")
        set_property(TARGET retreat_engine_api_test APPEND PROPERTY LINK_DEPENDS
            "${command_errors_golden}" "${derived_streams_golden}")
        target_compile_definitions(retreat_engine_api_test PRIVATE
            RETREAT_COMMAND_ERRORS_GOLDEN="/command_errors.json"
            RETREAT_DERIVED_STREAMS_GOLDEN="/derived_streams.json")
    else()
        target_compile_definitions(retreat_engine_api_test PRIVATE
            RETREAT_COMMAND_ERRORS_GOLDEN="${command_errors_golden}"
            RETREAT_DERIVED_STREAMS_GOLDEN="${derived_streams_golden}")
    endif()
endif()
