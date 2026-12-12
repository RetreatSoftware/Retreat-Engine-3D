// The platform layer's public face: what is different between the native app and the browser page, behind one
// set of items that both targets provide (the Rust build's `platform/` folder). Which target it is comes from the
// CMake definition RETREAT_PLATFORM_IS_WEB (retreat_engine_core), and the two implementation files
// `src/native.cpp` and `src/web.cpp` are the only source files with target-specific code: CMake compiles one of
// them. A game never checks the target; it calls `launch`.
#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_core/platform_traits.hpp"

namespace retreat::engine_platform {

// Native: scripts, snapshots and saves are files. Browser: they are fetched from the page's server or kept in memory.
inline constexpr bool has_file_system = !engine_core::platform_is_web;
// Native: `quit` and a script that ends exit the process (the exit code reaches CI). Browser: the page stays up so
// `__retreat.status()` can be read.
inline constexpr bool script_end_exits_app = engine_core::script_end_exits_app;

// A game's plugins: a plain function that installs its modules into the app (no capturing state, as for systems).
using AddGamePlugins = void (*)(engine_api::App&);

// THE entry point of every app. Native: reads the process arguments (`--commands <file>`, `--headless`,
// `--software-renderer`, ...: engine_core::LaunchOptions), opens an SDL3 window unless `--headless`, runs the frame
// loop and returns the process exit code (0 success; 1 failed script or fatal error; 2 bad arguments). Browser:
// reads the page URL's query (`?commands=<path>&seed=<n>&gpu=webgl2`), fetches the script, creates the GPU device
// on the page's canvas, arms the browser's frame loop and returns 0 at once (the game then lives in the page).
// `argc`/`argv` are ignored in the browser. The same call on both targets starts from the same state, so a script
// gives the same run in either.
[[nodiscard]] int launch(int argc, char** argv, std::string_view window_title, AddGamePlugins add_game_plugins);

// Where a finished snapshot goes. Native: `target/snapshots/cpp/<name>.png` in the working directory (temp file, then
// rename). Browser: the page's memory (`__retreat.snapshotPng(name)`). `name` must already be valid
// (`snapshot_file_name`). The error says what failed.
[[nodiscard]] std::expected<void, std::string> store_snapshot(std::string_view name, std::span<const std::uint8_t> png);

}  // namespace retreat::engine_platform
