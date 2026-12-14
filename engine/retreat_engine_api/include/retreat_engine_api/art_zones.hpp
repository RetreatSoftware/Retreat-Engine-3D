// Art zones (port of `art_zones.rs`): a client loads the art of a place when it needs it and frees the art no shown
// place uses. A game registers each zone's art with the engine (retreat_engine_art: register_art_zone); this is what
// a module needs to decide which zones are wanted. The engine knows no areas.
//
// Set WantedArtZones / RequiredArtZones from an Update system in the set `art_zone.systems`: the engine places,
// frees and holds right after it. A machine that never draws (NothingDrawn) places nothing and never holds.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

inline constexpr std::string_view art_zone_set = "art_zone.systems";

// A root entity that belongs to an art zone: despawned (with its children) when the zone is freed.
struct ArtZone {
    std::string zone;
};

// Which art zones this machine wants placed. Empty (the default): every registered zone.
struct WantedArtZones {  // NOLINT(bugprone-exception-escape): the implicit move of std::set may allocate
    std::optional<std::set<std::string, std::less<>>> only;

    [[nodiscard]] bool is_wanted(std::string_view zone) const {
        return !only.has_value() || only->contains(zone);
    }
};

// Zones the player must not act in before their art is drawn (the zone the own character stands in): while one is
// not ready, the engine shows a loading screen, runs and holds no input action and holds a running command script.
struct RequiredArtZones {  // NOLINT(bugprone-exception-escape): the implicit move of std::set may allocate
    std::set<std::string, std::less<>> zones;
};

/// Spawns a zone's art (usually background prefabs and lights), or forgets what the game kept about it.
using ArtZoneHook = void (*)(World& world, std::string_view zone);

struct ArtZoneEntry {
    ArtZoneHook place = nullptr;
    ArtZoneHook freed = nullptr;
    bool placed = false;
};

// Every registered art zone, by id.
struct ArtZoneRegistry {  // NOLINT(bugprone-exception-escape): MSVC's std::map allocates when moved
    std::map<std::string, ArtZoneEntry, std::less<>> zones;
};

// Zones a script keeps placed whatever WantedArtZones says (`art_zone.keep`).
struct KeptArtZones {  // NOLINT(bugprone-exception-escape): the implicit move of std::set may allocate
    std::set<std::string, std::less<>> zones;
};

// Registers `zone`: `place` spawns its art, `freed` runs after it was despawned. A zone registered twice is a
// FatalError naming it.
void register_art_zone(World& world, std::string_view zone, ArtZoneHook place, ArtZoneHook freed);

// Runs `place` and tags every named entity without a parent that it spawned with `ArtZone{zone}`, so freeing the zone
// despawns it. For art of a zone placed after its place hook (art over an entity that appears later).
void place_in_art_zone(World& world, std::string_view zone, const std::function<void(World&)>& place);

// Present while a required zone's art is not ready. The UI draws the loading screen from it; written by the engine.
struct ArtLoadingHold {};

// Present in an app that never draws (a server, a bot, `--no-render`): art is not loaded.
struct NothingDrawn {};

// Present under `--lean-scene` / `?lean_scene=1`: a game may leave out decorative art. The engine reads nothing.
struct LeanScene {};

// The entity is not drawn: a prefab replaced it (its collision stays). Never write its visibility for this.
struct HiddenByPrefab {};

}  // namespace retreat::engine_api
