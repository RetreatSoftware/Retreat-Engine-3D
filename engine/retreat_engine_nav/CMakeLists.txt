# Navigation grids for AI (port of navigation.rs): pure value types and A*, no engine internals, so a module
# links it and CoreSDK's math only.
retreat_add_library(retreat_engine_nav src/nav_boxes.cpp src/nav_grid.cpp)
target_link_libraries(retreat_engine_nav PUBLIC retreat_coresdk_math retreat_engine_api)
if(RETREAT_ENGINE_BUILD_TESTS)
    find_package(nlohmann_json CONFIG REQUIRED)
    retreat_add_test(retreat_engine_nav tests/nav_grid_test.cpp tests/nav_boxes_test.cpp)
    target_link_libraries(retreat_engine_nav_test PRIVATE nlohmann_json::nlohmann_json)
    # Golden file captured from the frozen Rust build (task G); the test names it.
    get_filename_component(nav_grid_golden
        "${CMAKE_CURRENT_SOURCE_DIR}/../../migration/reference/values/nav_grid.json" ABSOLUTE)
    if(EMSCRIPTEN)
        # The wasm test has no access to the repository's files: the golden file is embedded in the program.
        target_link_options(retreat_engine_nav_test PRIVATE "--embed-file=${nav_grid_golden}@/nav_grid.json")
        set_property(TARGET retreat_engine_nav_test APPEND PROPERTY LINK_DEPENDS "${nav_grid_golden}")
        target_compile_definitions(retreat_engine_nav_test PRIVATE RETREAT_NAV_GRID_GOLDEN="/nav_grid.json")
    else()
        target_compile_definitions(retreat_engine_nav_test PRIVATE RETREAT_NAV_GRID_GOLDEN="${nav_grid_golden}")
    endif()
    # Benchmark (not a test): mines-sized grid. Native only; the web builds skip it.
    if(NOT EMSCRIPTEN)
        add_executable(retreat_engine_nav_bench bench/nav_bench.cpp)
        target_link_libraries(retreat_engine_nav_bench PRIVATE retreat_engine_nav)
        retreat_apply_options(retreat_engine_nav_bench)
    endif()
endif()
