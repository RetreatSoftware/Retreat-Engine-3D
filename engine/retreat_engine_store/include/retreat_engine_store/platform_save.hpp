// The save backend of this platform, chosen by CMake (no #ifdef in the code): platform_save_native.cpp is files in
// `saves/` (working directory), platform_save_web.cpp is the page's `localStorage` (keys `retreat.save.<module>`).
// The platform layer (E3) calls make_platform_save_backend() when it builds the app; nothing else is needed from it.
#pragma once

#include <memory>
#include <string_view>

#include "retreat_engine_store/save_store.hpp"

namespace retreat::engine_store {

// The folder native saves go to, relative to the working directory: one `<module>.json` per module.
inline constexpr std::string_view native_save_directory = "saves";
// The prefix of a localStorage key in the browser.
inline constexpr std::string_view web_save_key_prefix = "retreat.save.";

[[nodiscard]] std::unique_ptr<SaveBackend> make_platform_save_backend();

// What `save.status` tells the player about where saves live on this platform.
[[nodiscard]] std::string_view platform_save_location();

}  // namespace retreat::engine_store
