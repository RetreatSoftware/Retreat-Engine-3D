// Art zones (port of `art_zones.rs`; contract `retreat_engine_api/art_zones.hpp`): the art of a place is loaded when
// it is wanted and freed when it is not.
//
// - `art_zone.stream` (Update, after the set `art_zone.systems`): places each zone that is wanted, required or kept
//   and not placed, frees each placed zone that is none of those (every ArtZone root despawned, a box a prefab had
//   hidden drawn again, then the freed hook).
// - While a required zone is not ready the resource ArtLoadingHold exists (the UI draws the loading screen, no input
//   action runs) and one piece of PendingCommandWork holds a running script. The server never waits for a client's
//   art (the Rust decision of 2026-12-07).
// - NothingDrawn: nothing is placed, nothing holds.
//
// Commands: `art_zone.keep|release <zone>`, `art_zone.status`, `assert.art_zone <zone> <unplaced|loading|ready>`,
// `assert.art_loading_hold <on|off>`.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/art_zones.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_assets {

inline constexpr std::string_view stream_art_zones_system = "art_zone.stream";

enum class ArtZoneStatus : std::uint8_t { Unplaced, Loading, Ready };

struct ArtZonePlan {
    std::vector<std::string> place{};
    std::vector<std::string> free{};
};

/// The zones to place and to free, each in the order of `zones` (id, placed). Pure.
[[nodiscard]] ArtZonePlan plan_art_zones(const std::vector<std::pair<std::string, bool>>& zones,
                                         const engine_api::WantedArtZones& wanted,
                                         const engine_api::RequiredArtZones& required,
                                         const engine_api::KeptArtZones& kept);

/// Must the player wait? True when a required zone is registered and not ready. Pure.
[[nodiscard]] bool hold_needed(const engine_api::RequiredArtZones& required,
                               const std::function<bool(std::string_view)>& registered,
                               const std::function<ArtZoneStatus(std::string_view)>& status);

/// Where `zone`'s art is on this machine.
[[nodiscard]] ArtZoneStatus art_zone_status(engine_api::World& world, std::string_view zone);

/// Part of install_asset_commands.
void install_art_zones(engine_api::App& app);

}  // namespace retreat::engine_assets
