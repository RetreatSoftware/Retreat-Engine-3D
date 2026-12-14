# Animation playback and blending, and what a character wears (task R4). No GPU objects and no platform code: it
# writes the local transforms of a model's nodes; the renderer skins by them.
retreat_add_library(retreat_engine_animation src/pose.cpp src/animation.cpp src/character.cpp)
target_link_libraries(retreat_engine_animation PUBLIC retreat_engine_assets retreat_engine_core retreat_coresdk_math
    PRIVATE retreat_engine_visuals)

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_animation tests/pose_test.cpp tests/animation_test.cpp)
    retreat_copy_gpu_runtime(retreat_engine_animation_test)
    set(sandbox_assets "${CMAKE_CURRENT_SOURCE_DIR}/../../sandbox/assets")
    get_filename_component(sandbox_assets "${sandbox_assets}" ABSOLUTE)
    if(EMSCRIPTEN)
        target_link_options(retreat_engine_animation_test PRIVATE "--embed-file=${sandbox_assets}/models@/assets/models")
        target_compile_definitions(retreat_engine_animation_test PRIVATE RETREAT_TEST_ASSETS="/assets")
    else()
        target_compile_definitions(retreat_engine_animation_test PRIVATE RETREAT_TEST_ASSETS="${sandbox_assets}")
    endif()
endif()
