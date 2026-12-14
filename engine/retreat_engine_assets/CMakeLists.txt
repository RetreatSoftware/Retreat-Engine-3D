# Assets (task R2): glTF and image loading, the asset server and its cache, meshes and materials as components, and
# `model.spawn` / `material.*`. No GPU objects and no platform code.
find_package(Stb REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_path(CGLTF_INCLUDE_DIR cgltf.h REQUIRED)

set(third_party src/third_party/stb_cgltf.cpp)
set_source_files_properties(${third_party} PROPERTIES COMPILE_OPTIONS -w)
retreat_add_library(retreat_engine_assets ${third_party}
    src/asset_path.cpp src/texture.cpp src/gltf.cpp src/asset_server.cpp src/fetch_backend.cpp
    src/shapes.cpp src/asset_commands.cpp src/prefab_file.cpp
    src/prefab.cpp src/art_zones.cpp src/hot_reload.cpp)
target_include_directories(retreat_engine_assets SYSTEM PRIVATE "${Stb_INCLUDE_DIR}" "${CGLTF_INCLUDE_DIR}")
target_link_libraries(retreat_engine_assets PUBLIC retreat_engine_core retreat_engine_gpu retreat_coresdk_math)
target_link_libraries(retreat_engine_assets PRIVATE nlohmann_json::nlohmann_json)

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_assets
        tests/asset_path_test.cpp tests/gltf_test.cpp tests/asset_commands_test.cpp
        tests/prefab_test.cpp tests/shapes_test.cpp tests/hot_reload_test.cpp)
    retreat_copy_gpu_runtime(retreat_engine_assets_test)
    # std::getenv in the asset scan test.
    target_compile_definitions(retreat_engine_assets_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    set(sandbox_assets "${CMAKE_CURRENT_SOURCE_DIR}/../../sandbox/assets")
    get_filename_component(sandbox_assets "${sandbox_assets}" ABSOLUTE)
    if(EMSCRIPTEN)
        target_link_options(retreat_engine_assets_test PRIVATE "--embed-file=${sandbox_assets}/models@/assets/models"
                            "--embed-file=${sandbox_assets}/textures@/assets/textures")
        target_compile_definitions(retreat_engine_assets_test PRIVATE RETREAT_TEST_ASSETS="/assets")
    else()
        target_compile_definitions(retreat_engine_assets_test PRIVATE RETREAT_TEST_ASSETS="${sandbox_assets}")
    endif()
endif()
