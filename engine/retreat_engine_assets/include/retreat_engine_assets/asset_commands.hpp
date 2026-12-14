// `model.spawn`, `material.set_color`, `material.set_texture`: the same ids, arguments and messages as the Rust
// build. Loads are PendingCommandWork, so a script's next line runs once the asset is there.
#pragma once

#include <memory>
#include <string_view>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/world.hpp"
#include "retreat_engine_assets/asset_server.hpp"

namespace retreat::engine_assets {

/// The PreUpdate system that applies finished loads.
inline constexpr std::string_view apply_loads_system = "assets.apply_loads";

/// Needs install_engine_commands. Install id `engine.assets`.
void install_asset_commands(engine_api::App& app, std::unique_ptr<AssetBackend> backend, bool has_file_system);

/// Puts a model's nodes and meshes under `root` (an entity named `name`), as children named `<name>/<node>`; with an
/// empty `name` they are unnamed (prefab parts: thousands of names would help nobody).
void instantiate_model(engine_api::World& world, engine_api::Entity root, std::string_view name,
                       const std::shared_ptr<const ModelData>& model);

}  // namespace retreat::engine_assets
