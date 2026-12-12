# Saves and server records: the JSON text layer that matches the frozen Rust build byte for byte, SaveStore,
# RecordStore, their memory and file backends and the platform's save backend. No engine core, GPU or window: a module
# links this (through retreat_engine_api's consumers) to keep its own documents. Commands and installation are in
# retreat_engine_core (store_install.cpp).
find_package(nlohmann_json CONFIG REQUIRED)
if(EMSCRIPTEN)
    set(retreat_store_platform_sources src/folder_lock_web.cpp src/platform_save_web.cpp)
else()
    set(retreat_store_platform_sources src/folder_lock_native.cpp src/platform_save_native.cpp)
endif()
retreat_add_library(retreat_engine_store
    src/json_equal.cpp src/json_float.cpp src/json_parse.cpp src/json_write.cpp
    src/save_store.cpp src/record_store.cpp src/record_journal.cpp
    src/file_io.cpp src/file_save_backend.cpp src/file_record_backend.cpp
    ${retreat_store_platform_sources})
target_link_libraries(retreat_engine_store PUBLIC nlohmann_json::nlohmann_json)

if(RETREAT_ENGINE_BUILD_TESTS)
    set(retreat_store_test_sources
        tests/json_text_test.cpp tests/save_store_test.cpp tests/record_store_test.cpp
        tests/file_backend_test.cpp tests/reference_files_test.cpp)
    if(NOT EMSCRIPTEN)
        # Two servers as two threads: the browser build is single-threaded.
        list(APPEND retreat_store_test_sources tests/file_threads_test.cpp)
    endif()
    retreat_add_test(retreat_engine_store ${retreat_store_test_sources})
    # Golden files of the frozen Rust build (task G) and real saved files; the tests name them. Under wasm the test
    # has no access to the repository, so the folders are embedded in the program.
    get_filename_component(store_values_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../migration/reference/values" ABSOLUTE)
    get_filename_component(store_saves_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../migration/reference/saves" ABSOLUTE)
    get_filename_component(store_dc_dir "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/dungeon_crawler" ABSOLUTE)
    get_filename_component(store_extra_dir "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/rust_goldens" ABSOLUTE)
    if(EMSCRIPTEN)
        target_link_options(retreat_engine_store_test PRIVATE
            "--embed-file=${store_values_dir}@/values"
            "--embed-file=${store_saves_dir}@/engine_saves"
            "--embed-file=${store_dc_dir}@/dungeon_crawler"
            "--embed-file=${store_extra_dir}@/rust_goldens")
        set_property(TARGET retreat_engine_store_test APPEND PROPERTY LINK_DEPENDS
            "${store_values_dir}/save_documents.json" "${store_extra_dir}/float_text.json")
        target_compile_definitions(retreat_engine_store_test PRIVATE
            RETREAT_STORE_VALUES_DIR="/values" RETREAT_STORE_ENGINE_SAVES_DIR="/engine_saves"
            RETREAT_STORE_DC_DIR="/dungeon_crawler" RETREAT_STORE_GOLDENS_DIR="/rust_goldens")
    else()
        target_compile_definitions(retreat_engine_store_test PRIVATE
            RETREAT_STORE_VALUES_DIR="${store_values_dir}" RETREAT_STORE_ENGINE_SAVES_DIR="${store_saves_dir}"
            RETREAT_STORE_DC_DIR="${store_dc_dir}" RETREAT_STORE_GOLDENS_DIR="${store_extra_dir}")
    endif()
endif()
