#include "files.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "retreat_engine_core/asset_paths.hpp"

namespace retreat::engine_ui {
namespace {

std::shared_ptr<engine_core::AssetLoad> failed_load(engine_core::AssetError error) {
    auto load = std::make_shared<engine_core::AssetLoad>();
    load->result = std::unexpected(std::move(error));
    return load;
}

}  // namespace

std::shared_ptr<engine_core::AssetLoad> load_ui_file(engine_api::World& world, std::string_view path, UiFileKind kind) {
    static constexpr std::array<std::string_view, 2> fonts{"ttf", "otf"};
    static constexpr std::array<std::string_view, 1> images{"png"};
    const bool font = kind == UiFileKind::Font;
    // Never the file system outside the assets folder: the UI's files are the game's own.
    const auto location = engine_core::resolve_asset_location(
        path, font ? "UI font" : "UI image", font ? std::span<const std::string_view>(fonts) : images, false);
    if (!location) {
        return failed_load(location.error());
    }
    auto* assets = world.try_resource<engine_core::Assets>();
    if (assets == nullptr || assets->source == nullptr) {
        return failed_load({.code = engine_core::AssetErrorCode::NoSource, .message = "this app cannot load assets"});
    }
    return assets->source->load(*location);
}

UiFileLoads load_theme_files(engine_api::World& world, const engine_api::UiTheme& theme) {
    UiFileLoads loads;
    for (const std::string& path : theme.art.image_paths()) {
        loads.emplace(path, load_ui_file(world, path, UiFileKind::Image));
    }
    for (const std::string& path : {theme.title_font, theme.body_font}) {
        if (!path.empty() && !loads.contains(path)) {
            loads.emplace(path, load_ui_file(world, path, UiFileKind::Font));
        }
    }
    return loads;
}

std::size_t finished_count(const UiFileLoads& loads) {
    return static_cast<std::size_t>(
        std::ranges::count_if(loads, [](const auto& entry) { return entry.second->result.has_value(); }));
}

}  // namespace retreat::engine_ui
