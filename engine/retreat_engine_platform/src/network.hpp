// Installs `--server` / `--connect` (web: `?connect=`) on a built App. One of native_network.cpp and web_network.cpp
// is compiled (CMake).
#pragma once

#include <expected>
#include <string>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_core/launch_options.hpp"

namespace retreat::engine_platform {

// Call after the game's plugins (their client commands are then allowed) and before the app starts. Does nothing
// without a network option. The error says what failed.
[[nodiscard]] std::expected<void, std::string> install_network(engine_api::App& app,
                                                               const engine_core::LaunchOptions& options);

}  // namespace retreat::engine_platform
