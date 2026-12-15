// Ray, shape and arc casts against the bodies of a BodyStore (the Rust `cast_ray` / `cast_shape` /
// `cast_arc_at`). Read only: a cast never changes the world, and it sees the bodies where they are now.
//
// What a cast meets: every live body that is not intangible and passes the filter. The closest hit wins;
// equal distances are won by the smaller key (the name).
//
// Conventions (the Rust build's, from parry):
// - `distance` is measured along the normalized direction; `max_distance` is inclusive and may be 0.
// - A shape cast that starts overlapping hits at distance 0. One that starts only touching (within
//   `touch_distance`) hits at 0 when it closes on the body, and misses it when it moves away or along it, so a
//   second cast from where a first one stopped is free to leave. A ray that
//   starts inside a body reports a zero normal and its own origin as the point.
// - `point` is on the body's surface, `normal` points out of the body (towards the caster). Where the touch
//   is a line or a face, the point is the middle of the touching patch.
// - An invalid cast (non-finite value, zero direction, negative max, invalid shape, rotation not of unit
//   length) hits nothing.
//
// A cast at past poses (lag compensation) passes a PastScene: its targets replace every moving body.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "retreat_engine_physics/body_store.hpp"

namespace retreat::engine_physics {

// Shapes closer than this count as touching.
inline constexpr float touch_distance = 1e-4F;

struct RayCast {
    coresdk_math::Vec3 origin;
    coresdk_math::Vec3 direction;  // any non-zero length
    float max_distance = 0.0F;
};

// A shape swept from `origin` (its center), keeping `rotation`.
struct ShapeCast {
    Shape shape;
    coresdk_math::Vec3 origin;
    coresdk_math::Quat rotation;
    coresdk_math::Vec3 direction;  // any non-zero length
    float max_distance = 0.0F;
};

// A swing: balls swept from `origin` along `rays` directions spread evenly across `arc_degrees` around
// `forward`, turning about `up`. A wall stops its ball; a body behind another on the same ball is not touched.
struct ArcCast {
    coresdk_math::Vec3 origin;
    coresdk_math::Vec3 forward;
    coresdk_math::Vec3 up;
    float arc_degrees = 0.0F;  // the whole arc, 0 (a thrust) to 360
    float reach = 0.0F;
    float radius = 0.0F;     // of each ball
    std::uint32_t rays = 1;  // at least 1; 1 is a thrust along `forward`
};

struct QueryFilter {
    std::span<const BodyId> exclude;  // usually the caster itself
    bool fixed_only = false;          // meet static bodies only (an intangible character's casts)
};

struct CastHit {
    BodyKey key;
    std::optional<BodyId> id;         // empty for a past target
    std::optional<std::size_t> past;  // the index of a past target in its PastScene
    float distance = 0.0F;
    coresdk_math::Vec3 point;
    coresdk_math::Vec3 normal;
};

// A moving body where it was.
struct PastTarget {
    BodyKey key;
    Shape shape;
    coresdk_math::Vec3 center;
    coresdk_math::Quat rotation;
};

struct PastScene {
    std::span<const PastTarget> targets;
    // Static bodies for which this is true are left out: the history has them at that time.
    std::function<bool(const BodyKey&)> replaces_static;
};

// With `past`, the store's moving bodies are not met: the past targets are (unless the filter is fixed_only).
[[nodiscard]] std::optional<CastHit> cast_ray(const BodyStore& store, const RayCast& cast,
                                              const QueryFilter& filter = {}, const PastScene* past = nullptr);
[[nodiscard]] std::optional<CastHit> cast_shape(const BodyStore& store, const ShapeCast& cast,
                                                const QueryFilter& filter = {}, const PastScene* past = nullptr);

// The box a cast sweeps (grown by a rounding margin); empty for an invalid cast. What misses it cannot be hit.
[[nodiscard]] std::optional<Aabb> swept_box(const RayCast& cast);
[[nodiscard]] std::optional<Aabb> swept_box(const ShapeCast& cast);

// The unit directions of an arc's balls, from one end to the other. Empty when `forward` or `up` is zero or
// not finite, or the arc is not finite.
[[nodiscard]] std::vector<coresdk_math::Vec3> arc_directions(coresdk_math::Vec3 forward, coresdk_math::Vec3 up,
                                                             float arc_degrees, std::uint32_t rays);

// Every body the swing touches, each once (its nearest touch), sorted by key.
[[nodiscard]] std::vector<CastHit> cast_arc(const BodyStore& store, const ArcCast& cast,
                                            const QueryFilter& filter = {});

}  // namespace retreat::engine_physics
