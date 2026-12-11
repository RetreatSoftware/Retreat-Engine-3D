# Dependencies of every native preset (native-debug included): static CRT, release only.
# Why release only: one runtime library (/MT) everywhere, which ASan needs, halves dependency build
# time and disk, and keeps a debug game playable. Built with cl.exe (vcpkg's default, ABI-compatible
# with clang-cl) from the pinned MSVC toolset.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)
# The same MSVC toolset as engine/toolchain.json (toolchain.test.mjs keeps them equal).
set(VCPKG_PLATFORM_TOOLSET v145)
set(VCPKG_PLATFORM_TOOLSET_VERSION 14.52)
