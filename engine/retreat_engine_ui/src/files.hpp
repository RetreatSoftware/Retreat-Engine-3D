// The files the UI reads (theme fonts and art, item icons): through the app's AssetSource, so a result may arrive on
// a later frame (the browser fetches).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/ui_theme.hpp"
#include "retreat_engine_api/world.hpp"
#include "retreat_engine_core/asset_source.hpp"

namespace retreat::engine_ui {

enum class UiFileKind : std::uint8_t { Font, Image };

// Starts reading a file of the assets folder; never null. A refused path or an app without a source is a finished
// load with the error.
[[nodiscard]] std::shared_ptr<engine_core::AssetLoad> load_ui_file(engine_api::World& world, std::string_view path,
                                                                   UiFileKind kind);

// The loads by asset path.
using UiFileLoads = std::map<std::string, std::shared_ptr<engine_core::AssetLoad>, std::less<>>;

// Every file a theme names, started.
[[nodiscard]] UiFileLoads load_theme_files(engine_api::World& world, const engine_api::UiTheme& theme);
[[nodiscard]] std::size_t finished_count(const UiFileLoads& loads);

}  // namespace retreat::engine_ui
