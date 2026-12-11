# The one way a Retreat C++ library and its test are declared. Flags are set per target here, never
# per directory, so they cannot leak into fetched dependencies. Nothing engine-specific: the first
# CoreSDK C++ task moves this file to Retreat-CoreSDK (see CLAUDE.md, "C++ toolchain").
include_guard(GLOBAL)

# Repository root, used to keep absolute build paths out of __FILE__ and debug info.
get_filename_component(RETREAT_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

# The folder of clang's sanitizer runtime libraries and DLLs (native sanitizer builds only).
if(RETREAT_SANITIZE)
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" /clang:-print-resource-dir
                    OUTPUT_VARIABLE retreat_resource_dir OUTPUT_STRIP_TRAILING_WHITESPACE
                    COMMAND_ERROR_IS_FATAL ANY)
    file(TO_CMAKE_PATH "${retreat_resource_dir}/lib/windows" RETREAT_SANITIZER_DIR)
endif()

function(retreat_apply_options target)
    target_compile_features(${target} PUBLIC cxx_std_23)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    if(EMSCRIPTEN)
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Werror
            -ffp-contract=off
            -fwasm-exceptions
            "-ffile-prefix-map=${RETREAT_SOURCE_ROOT}=.")
        target_compile_definitions(${target} PRIVATE
            $<$<CONFIG:Debug>:_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST>)
        target_link_options(${target} PUBLIC
            -fwasm-exceptions -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576)
    else()
        # /GF- (no string pooling): a cl.exe-built dependency (every vcpkg port) and clang-cl code emit an
        # equal string literal as one COMDAT; lld-link keeps cl.exe's less aligned copy, which clang reads
        # with movaps, and the program crashes before main (found with libdatachannel, spike N).
        # clang-cl: /W4 is -Wall -Wextra (its -Wall means -Weverything). /clang: options come after
        # any /fp: option, so contraction stays off. -gline-tables-only keeps build/ small and is
        # embedded in the object, which sccache can cache (a shared .pdb it cannot).
        target_compile_options(${target} PRIVATE
            /W4 /WX /EHsc /utf-8 /GF-
            /clang:-ffp-contract=off
            "/clang:-ffile-prefix-map=${RETREAT_SOURCE_ROOT}=."
            $<$<CONFIG:Debug>:-gline-tables-only>)
        target_compile_definitions(${target} PRIVATE $<$<CONFIG:Debug>:_MSVC_STL_HARDENING=1>)
        target_link_options(${target} PUBLIC $<$<CONFIG:Debug>:/INCREMENTAL:NO>)
        if(RETREAT_SANITIZE)
            target_compile_options(${target} PRIVATE
                -fsanitize=address,undefined -fno-sanitize=vptr,function -fno-sanitize-recover=all)
            # The dependencies are built without ASan; without these the MSVC STL's annotation
            # check fails the link.
            target_compile_definitions(${target} PUBLIC
                _DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION _DISABLE_OPTIONAL_ANNOTATION)
            # CMake calls lld-link itself, so the runtimes clang's driver would add are named here
            # (static CRT: the shared ASan DLL plus its static thunk).
            target_link_options(${target} PUBLIC
                "/LIBPATH:${RETREAT_SANITIZER_DIR}"
                clang_rt.asan_dynamic-x86_64.lib
                /WHOLEARCHIVE:clang_rt.asan_static_runtime_thunk-x86_64.lib
                clang_rt.ubsan_standalone-x86_64.lib
                clang_rt.ubsan_standalone_cxx-x86_64.lib)
        endif()
    endif()
endfunction()

# retreat_add_library(<name> <sources...>): a static library with public headers in include/.
function(retreat_add_library name)
    add_library(${name} STATIC ${ARGN})
    target_include_directories(${name} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    retreat_apply_options(${name})
endfunction()

# retreat_add_test(<library> <sources...>): the library's one test executable, <library>_test.
function(retreat_add_test library)
    set(test_name ${library}_test)
    add_executable(${test_name} ${ARGN})
    target_link_libraries(${test_name} PRIVATE ${library} GTest::gtest_main)
    retreat_apply_options(${test_name})
    if(EMSCRIPTEN)
        # Runs under node (CTest uses the Emscripten toolchain's emulator). EXIT_RUNTIME makes a
        # failing test's exit code reach CTest.
        target_link_options(${test_name} PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
    endif()
    add_test(NAME ${test_name} COMMAND ${test_name} --gtest_brief=1)
    if(RETREAT_SANITIZE)
        set_tests_properties(${test_name} PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${RETREAT_SANITIZER_DIR}")
    endif()
endfunction()
