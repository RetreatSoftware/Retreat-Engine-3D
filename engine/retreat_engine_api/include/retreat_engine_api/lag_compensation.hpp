// Lag compensation: judging a shot against what the shooter saw (port of `lag_compensation.rs`). The engine knows
// no weapons.
//
// How it fits together:
//  1. A client draws the other players from the server's own past states (`RemoteInterpolation`); `NetViewTick`
//     says which server tick they are drawn at.
//  2. The client's fire input carries that number: `rifle.fire <yaw> <pitch> <view_tick>`.
//  3. The command (the same line on the server and in the shooter's prediction) casts with `cast_ray_at`: every
//     moving body is where it was at that server tick; fixed bodies are where they are. Exclude the shooter, and
//     anything that cannot be hit now (a dead player).
//
// The view tick is a client's claim. The server keeps `max_rewind_ticks` ticks of history and treats an older (or
// newer) number as the nearest it has. Only poses are rewound: check health and the like against the present.
// A tick of 0 or less, or no history (single player), casts against the present. A hit on a body removed since
// reports its retired entity and name.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_api/physics_queries.hpp"

namespace retreat::engine_api {

// How far back the server can look: one second at 64 ticks per second.
inline constexpr std::uint64_t max_rewind_ticks = 64;

// The number to put in an input line: the view tick, or 0 (= "now") without one.
[[nodiscard]] inline double view_tick_for_input(const NetViewTick& view) {
    return view.view.value_or(0.0);
}

// The engine's lag-compensated casts (a resource the engine installs).
struct LagCaster {
    std::optional<CastHit> (*ray)(World&, const RayCast&, double view_tick) = nullptr;
    std::optional<CastHit> (*shape)(World&, const ShapeCast&, double view_tick) = nullptr;
    std::vector<CastHit> (*arc)(World&, const ArcCast&, double view_tick) = nullptr;
};

// FatalError when no engine installed a LagCaster.
[[nodiscard]] std::optional<CastHit> cast_ray_at(World& world, const RayCast& cast, double view_tick);
[[nodiscard]] std::optional<CastHit> cast_shape_at(World& world, const ShapeCast& cast, double view_tick);
// Balls swept like `cast_arc`, each against the past; every body once (its nearest touch), sorted by name.
[[nodiscard]] std::vector<CastHit> cast_arc_at(World& world, const ArcCast& cast, double view_tick);

}  // namespace retreat::engine_api
