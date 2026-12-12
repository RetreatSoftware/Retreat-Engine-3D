# Audio (task U4): sound playback, positional sound, one-shot sound events and the `audio.*` commands, over miniaudio
# (native devices; Web Audio in the browser). Asset bytes come from retreat_engine_core's AssetSource.
find_path(MINIAUDIO_INCLUDE_DIR miniaudio.h REQUIRED)

set(third_party src/third_party/miniaudio_impl.cpp)
set_source_files_properties(${third_party} PROPERTIES COMPILE_OPTIONS -w)
retreat_add_library(retreat_engine_audio
    ${third_party} src/audio_output.cpp src/audio_commands.cpp src/audio_systems.cpp src/mix.cpp)
target_include_directories(retreat_engine_audio PRIVATE src)
target_include_directories(retreat_engine_audio SYSTEM PRIVATE "${MINIAUDIO_INCLUDE_DIR}")
target_link_libraries(retreat_engine_audio PUBLIC retreat_engine_core)
# The same in every file that includes miniaudio.h: they change its struct layouts. No resource manager (it wants a
# thread, which the web build does not have), no encoders or generators.
target_compile_definitions(retreat_engine_audio PRIVATE MA_NO_RESOURCE_MANAGER MA_NO_ENCODING MA_NO_GENERATION)
# Frames per device period (0: miniaudio's default). The browser mixes on the main thread, so a longer period
# rides over long frames instead of crackling.
if(EMSCRIPTEN)
    target_compile_definitions(retreat_engine_audio PRIVATE RETREAT_AUDIO_PERIOD_FRAMES=2048)
else()
    target_compile_definitions(retreat_engine_audio PRIVATE RETREAT_AUDIO_PERIOD_FRAMES=0)
endif()

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_audio tests/mix_test.cpp tests/output_test.cpp tests/audio_commands_test.cpp)
endif()
