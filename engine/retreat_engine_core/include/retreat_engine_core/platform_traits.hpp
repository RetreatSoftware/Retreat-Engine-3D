// The one place the core asks "native or browser?" (the Rust `platform::SCRIPT_END_EXITS_APP`). The platform layer
// (E3) owns every other target difference; when E3 lands this constant moves into it.
#pragma once

namespace retreat::engine_core {

// Native: `quit` and a failed script exit the process, so the exit code reaches CI. Browser: the page stays up so
// `__retreat.status()` can be read.
#ifdef __EMSCRIPTEN__
inline constexpr bool script_end_exits_app = false;
#else
inline constexpr bool script_end_exits_app = true;
#endif

}  // namespace retreat::engine_core
