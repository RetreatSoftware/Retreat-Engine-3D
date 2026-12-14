# A tiny library that proves the toolchain: C++23 on both targets and the float rules. Not engine code.
retreat_add_library(retreat_engine_probe src/probe.cpp src/contraction.cpp)
if(NOT EMSCRIPTEN)
    # Give the compiler a fused multiply-add it could use; only -ffp-contract=off stops it. Without
    # this the contraction test passes whatever the flag says (the x86-64 baseline has no FMA).
    set_source_files_properties(src/contraction.cpp PROPERTIES COMPILE_OPTIONS -mfma)
endif()
if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_probe tests/probe_test.cpp)
    if(NOT EMSCRIPTEN)
        # `/GF-` of retreat_apply_options: a pooled literal is a `??_C@` symbol in the library, and a
        # equal literal in a cl.exe-built library (the MSVC CRT and STL) could then be picked for our code,
        # which may read it with an aligned load and crash.
        get_filename_component(llvm_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        add_test(NAME retreat_engine_probe_literals_not_pooled
                 COMMAND "${llvm_bin}/llvm-nm.exe" $<TARGET_FILE:retreat_engine_probe>)
        set_tests_properties(retreat_engine_probe_literals_not_pooled PROPERTIES
                             FAIL_REGULAR_EXPRESSION "[?][?]_C@")
    endif()
endif()
