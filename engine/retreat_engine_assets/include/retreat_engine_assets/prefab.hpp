// Placing prefabs (port of `prefab.rs`): the same ids, arguments, states and messages.
//
// - `prefab.spawn <name> <path> <x> <y> <z> <yaw_degrees>`: places it; the script waits until every part is in the
//   world and fails when the file or a part cannot load.
// - `prefab.replace <placeholder> <name> <path> ...`: the same, then the entity `<placeholder>` is no longer drawn
//   (HiddenByPrefab; its collision stays). A missing prefab file keeps the placeholder and the script goes on; a
//   broken one still fails.
// - `prefab.spawn_in_background` / `prefab.replace_in_background`: the script does not wait; a broken file or part
//   still fails the running script.
// - `prefab.wait_loaded`: holds the script until no prefab is loading. Its timeout restarts with every prefab shown
//   and every part model that arrives.
// - `assert.prefab <name> <shown|missing|not_drawn>`.
//
// A prefab is shown only when every part's model and texture is there, then all its parts appear at once: each part
// an unnamed child with the model below it, sharing meshes and materials with every other copy. Where nothing is
// drawn (NothingDrawn) nothing is loaded.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_assets {

/// The PreUpdate system that places the prefabs whose art arrived (after `assets.apply_loads`).
inline constexpr std::string_view advance_prefabs_system = "prefab.advance";

enum class PrefabState : std::uint8_t { Loading, Shown, Missing, NotDrawn };

/// Part of install_asset_commands.
void install_prefabs(engine_api::App& app);

[[nodiscard]] bool is_prefab_loading(engine_api::World& world, engine_api::Entity entity);
/// Called before a prefab is despawned on purpose (an art zone freed): a placeholder it hid is drawn again.
void forget_prefab(engine_api::World& world, engine_api::Entity entity);

/// Distinct prefab files held now (`perf.assets`).
[[nodiscard]] std::size_t prefab_count(engine_api::World& world);

}  // namespace retreat::engine_assets
