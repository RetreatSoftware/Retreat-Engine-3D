// Where moving bodies were, by server tick (port of `net/lag_compensation.rs`). A resource of every app with
// physics; only the net layer records into it, so without a network it is empty and casts meet the present.
//
//  - The server records every replicated body and NetPose entity after each tick, `max_rewind_ticks` deep; a client
//    records the states it receives (the same numbers).
//  - Between two recorded ticks a pose is interpolated; outside the history the nearest record is used.
//  - An entity the server held back in a state (send budget) is not recorded at that tick but marked held: it is
//    interpolated between its records on either side.
//  - Never part of a rewind or of state.hash: it only holds the server's past.
//  - `near` is the near-only rewind (scaling plan S5): per entity an anchor (its newest record) and per tick the
//    longest ordinary step bound how far an entity can be from its anchor at a view, so far ones are not
//    interpolated. Same entries as `at` for everything that may reach the cast.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/physics_body.hpp"

namespace retreat::engine_physics_app {

// A recorded step longer than this (metres) is a jump: the entity is then rewound by every cast until the jump
// leaves the rewound ticks, and the step does not widen the reach of every other entity.
inline constexpr float max_ordinary_step = 1.0F;

struct PastBody {
    // Empty for a bodyless NetPose entity: it can be drawn in the past but not hit.
    std::optional<engine_api::PhysicsBody> description;
    coresdk_math::Vec3 translation{};
    coresdk_math::Quat rotation{};
};

using PastBodies = std::map<std::string, PastBody, std::less<>>;
using HeldNames = std::set<std::string, std::less<>>;

// Deterministic (no libm) spherical interpolation along the shorter arc.
[[nodiscard]] coresdk_math::Quat slerp_rotation(coresdk_math::Quat from, coresdk_math::Quat to, float fraction);

class PoseHistory {  // NOLINT(bugprone-exception-escape): MSVC's std::map allocates when moved
public:
    // Records the state after server tick `tick`, keeping `depth` ticks. Names in `held` are left out and marked.
    void record(std::uint64_t tick, PastBodies bodies, std::uint64_t depth, HeldNames held = {});
    void clear();

    [[nodiscard]] std::optional<std::uint64_t> newest() const;
    // Whether `name` has a pose at `view` (clamped to the recorded ticks). False with no history.
    [[nodiscard]] bool is_at(std::string_view name, double view) const;
    // Every entity at `view`; empty with no history.
    [[nodiscard]] PastBodies at(double view) const;
    // The entries of `at` whose entity may lie within reach, in name order. `may_reach(translation, reach)` must be
    // true for every translation whose sphere of radius `reach` may touch what is cast.
    [[nodiscard]] std::vector<std::pair<std::string, PastBody>> near(
        double view, const std::function<bool(coresdk_math::Vec3, float)>& may_reach) const;

private:
    struct Anchor {
        std::uint64_t tick = 0;
        coresdk_math::Vec3 translation{};
        // The largest bounding radius plus shape offset of its records since it appeared.
        float reach = 0.0F;
        // The newest tick with a step of it longer than max_ordinary_step (or not finite).
        std::optional<std::uint64_t> jumped_at;
    };
    struct View {
        double view = 0.0;
        std::uint64_t before = 0;  // the newest recorded tick at or before `view`
    };

    void note_anchors(std::uint64_t tick, const PastBodies& recorded);
    void rebuild_anchors();
    [[nodiscard]] bool is_held(std::uint64_t tick, std::string_view name) const;
    [[nodiscard]] std::optional<View> clamp_view(double view) const;
    [[nodiscard]] std::optional<PastBody> pose_at(std::string_view name, const View& view) const;

    std::map<std::uint64_t, PastBodies> ticks_;
    std::map<std::uint64_t, HeldNames> held_;
    std::map<std::string, Anchor, std::less<>> anchors_;
    // Per tick: the longest ordinary step any entity made from its previous record to the one at that tick.
    std::map<std::uint64_t, float> steps_;
};

}  // namespace retreat::engine_physics_app
