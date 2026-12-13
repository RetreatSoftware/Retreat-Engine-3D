# The C++ Engine Sandbox executable (task E3): `retreat_sandbox`, run by the C++ verify lane
# (`scripts/verify/<stem>.cmds`) natively and, built for the web, by `scripts/web/build_web.mjs --cpp`.
add_executable(retreat_sandbox src/main.cpp src/tally.cpp)
target_link_libraries(retreat_sandbox PRIVATE retreat_engine_platform retreat_engine_physics_cmd)
retreat_apply_options(retreat_sandbox)
retreat_copy_gpu_runtime(retreat_sandbox)
if(EMSCRIPTEN)
    # A page, not a node program (the other targets' tests run under node).
    target_link_options(retreat_sandbox PRIVATE -sENVIRONMENT=web -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2)
endif()
