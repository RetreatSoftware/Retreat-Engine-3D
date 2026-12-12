// The target facts the core asks about ("native or browser?"). The value comes from the CMake definition
// RETREAT_PLATFORM_IS_WEB (retreat_engine_core's CMakeLists.txt: 1 under Emscripten, else 0), so no header carries a
// target `#ifdef`; the only source files that do are the platform layer's `native.cpp` and `web.cpp`
// (retreat_engine_platform). The platform layer re-exports these in `platform.hpp`.
#pragma once

namespace retreat::engine_core {

// True when built for the browser.
inline constexpr bool platform_is_web = RETREAT_PLATFORM_IS_WEB != 0;

// Native: `quit` and a failed script exit the process, so the exit code reaches CI. Browser: the page stays up so
// `__retreat.status()` can be read.
inline constexpr bool script_end_exits_app = !platform_is_web;

}  // namespace retreat::engine_core
