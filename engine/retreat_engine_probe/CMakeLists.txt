# A tiny library that proves the toolchain: C++23 on both targets and the float rules. Not engine code.
retreat_add_library(retreat_engine_probe src/probe.cpp src/contraction.cpp)
if(NOT EMSCRIPTEN)
    # Give the compiler a fused multiply-add it could use; only -ffp-contract=off stops it. Without
    # this the contraction test passes whatever the flag says (the x86-64 baseline has no FMA).
    set_source_files_properties(src/contraction.cpp PROPERTIES COMPILE_OPTIONS -mfma)
endif()
if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_probe tests/probe_test.cpp)
endif()
