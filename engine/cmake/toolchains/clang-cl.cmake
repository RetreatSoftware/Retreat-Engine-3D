# Chain-loaded by vcpkg for every native preset. The tool locations come from the environment that
# scripts/cpp/cpp.mjs sets up (pinned LLVM plus the MSVC environment), so no machine path is committed.
if(NOT DEFINED ENV{RETREAT_LLVM_ROOT} OR NOT DEFINED ENV{INCLUDE})
    message(FATAL_ERROR "C++ toolchain environment missing. Run `node scripts/cpp/cpp.mjs build <preset>` "
                        "from the repository root instead of calling cmake directly.")
endif()

file(TO_CMAKE_PATH "$ENV{RETREAT_LLVM_ROOT}" retreat_llvm_root)
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(CMAKE_C_COMPILER "${retreat_llvm_root}/bin/clang-cl.exe")
set(CMAKE_CXX_COMPILER "${retreat_llvm_root}/bin/clang-cl.exe")
set(CMAKE_LINKER "${retreat_llvm_root}/bin/lld-link.exe")
