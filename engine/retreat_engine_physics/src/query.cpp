#include "retreat_engine_physics/query.hpp"

#include <algorithm>
#include <numbers>

#include "cast_shapes.hpp"
#include "ccd.hpp"
#include "internal_faces.hpp"
#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_coresdk_math/trig.hpp"
#include "retreat_engine_physics/finite.hpp"

namespace retreat::engine_physics {
namespace {

using coresdk_math::inverse_rotate;
using coresdk_math::max_of;
using coresdk_math::min_of;
using coresdk_math::Quat;
using coresdk_math::Vec3;

// Room for rounding, so a body exactly touching the swept box is never skipped.
constexpr float swept_box_margin = 0.01F;
// How much thinner than the character the guard's sweep is, so what it rests on is not "ahead".
constexpr float ccd_skin = 0.02F;
// Surfaces one tick's travel may slide along before the guard stops it outright (a corner has two or three).
constexpr int ccd_slides = 4;

struct Candidate {
    const BodyKey* key = nullptr;  // into the store
    std::optional<BodyId> id;      // empty for a past target
    Placed placed;
    std::optional<std::size_t> past;
};

[[nodiscard]] bool is_excluded(const QueryFilter& filter, BodyId id) {
    return std::ranges::find(filter.exclude, id) != filter.exclude.end();
}

// A cheap first test: an upper bound of the shape's extent around its center misses `box`, so its bounds do too.
[[nodiscard]] bool is_far(const Shape& shape, Vec3 center, const Aabb& box) {
    const float reach = shape.half.x + shape.half.y + shape.half.z + shape.radius + shape.half_height;
    const Vec3 r{reach, reach, reach};
    return !overlaps({center - r, center + r}, box);
}

// The bodies a cast through `box` may meet, sorted by key (so the first of two equal hits is the smaller key).
[[nodiscard]] std::vector<Candidate> candidates_in(const BodyStore& store, const Aabb& box, const QueryFilter& filter,
                                                   const PastScene* past = nullptr) {
    std::vector<Candidate> candidates;
    std::vector<BodyId> statics;
    store.statics_overlapping(box, statics);
    for (const BodyId id : statics) {
        if (store.static_flags(id) != 0 || is_excluded(filter, id) ||
            (past != nullptr && past->replaces_static(store.static_body(id).key))) {
            continue;
        }
        const StaticBody& body = store.static_body(id);
        candidates.push_back({.key = &body.key,
                              .id = id,
                              .placed = {.shape = body.shape, .center = body.center, .rotation = body.rotation},
                              .past = {}});
    }
    if (!filter.fixed_only && past != nullptr) {
        for (std::size_t index = 0; index < past->targets.size(); ++index) {
            const PastTarget& body = past->targets[index];
            if (overlaps(bounds_of(body.shape, body.center, body.rotation), box)) {
                candidates.push_back({.key = &body.key,
                                      .id = {},
                                      .placed = {.shape = body.shape, .center = body.center, .rotation = body.rotation},
                                      .past = index});
            }
        }
    } else if (!filter.fixed_only) {
        const auto slots = store.moving_slots();
        for (std::uint32_t slot = 0; slot < slots.size(); ++slot) {
            const MovingBody& body = slots[slot];
            if (!body.alive || body.intangible) {
                continue;
            }
            const BodyId id = store.moving_id(slot);
            const Vec3 center = body.center();
            if (is_far(body.shape, center, box) || !overlaps(bounds_of(body.shape, center, body.rotation), box) ||
                is_excluded(filter, id)) {
                continue;
            }
            candidates.push_back({.key = &body.key,
                                  .id = id,
                                  .placed = {.shape = body.shape, .center = center, .rotation = body.rotation},
                                  .past = {}});
        }
    }
    std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) { return *a.key < *b.key; });
    return candidates;
}

// The box around `bounds` (a shape at the start) and the same moved by `travel`.
[[nodiscard]] Aabb swept(const Aabb& bounds, Vec3 travel) {
    return grown({min_of(bounds.low, bounds.low + travel), max_of(bounds.high, bounds.high + travel)},
                 swept_box_margin);
}

// The unit direction, or empty when the cast is invalid.
[[nodiscard]] std::optional<Vec3> unit_direction(Vec3 origin, Vec3 direction, float max_distance) {
    if (!is_finite(origin) || !is_finite(direction) || !is_finite(max_distance) || max_distance < 0.0F) {
        return std::nullopt;
    }
    const Vec3 unit = normalize_or(direction, {});
    if (length_squared(unit) == 0.0F) {
        return std::nullopt;
    }
    return unit;
}

[[nodiscard]] bool is_unit(Quat q) {
    const float squared = (q.x * q.x) + (q.y * q.y) + (q.z * q.z) + (q.w * q.w);
    return coresdk_math::abs_of(squared - 1.0F) < 1e-3F;
}

// The seam rule of the narrow phase, for casts: a hit on a tiled static box never reports a normal out of a face
// its neighbours cover. A hit wholly on such a face is the neighbour's (false: drop it), unless the caller excluded
// a fixed body, which may be that neighbour.
[[nodiscard]] bool apply_seam_rule(const BodyStore& store, const Candidate& candidate, const QueryFilter& filter,
                                   ShapeHit& hit) {
    if (!candidate.id.has_value() || !candidate.id->is_static() || candidate.placed.shape.type != ShapeType::Cuboid) {
        return true;
    }
    const FaceMask internal = store.internal_faces(*candidate.id);
    const Vec3 local = inverse_rotate(candidate.placed.rotation, hit.normal);
    if (internal == 0 || !leans_into_internal_face(local, internal)) {
        return true;
    }
    Vec3 kept = local;
    for (int axis = 0; axis < 3; ++axis) {
        if ((internal & face_bit(axis, local[axis] < 0.0F)) != 0) {
            (axis == 0 ? kept.x : axis == 1 ? kept.y : kept.z) = 0.0F;
        }
    }
    if (length_squared(kept) < 1e-6F) {
        return std::ranges::any_of(filter.exclude, [](BodyId id) { return id.is_static(); });
    }
    hit.normal = rotate(candidate.placed.rotation, normalize_or(kept, {}));
    return true;
}

// The closest of the candidates' hits; the earlier (smaller key) wins a tie.
template <class Cast>
[[nodiscard]] std::optional<CastHit> closest(const BodyStore& store, const std::vector<Candidate>& candidates,
                                             const QueryFilter& filter, const Cast& cast) {
    std::optional<ShapeHit> best;
    const Candidate* winner = nullptr;
    for (const Candidate& candidate : candidates) {
        std::optional<ShapeHit> hit = cast(candidate.placed);
        if (hit.has_value() && (!best.has_value() || hit->distance < best->distance) &&
            apply_seam_rule(store, candidate, filter, *hit)) {
            best = hit;
            winner = &candidate;
        }
    }
    if (winner == nullptr || !best.has_value()) {
        return std::nullopt;
    }
    return CastHit{.key = *winner->key,
                   .id = winner->id,
                   .past = winner->past,
                   .distance = best->distance,
                   .point = best->point,
                   .normal = best->normal};
}

}  // namespace

std::optional<Aabb> swept_box(const RayCast& cast) {
    const std::optional<Vec3> direction = unit_direction(cast.origin, cast.direction, cast.max_distance);
    if (!direction.has_value()) {
        return std::nullopt;
    }
    return swept({cast.origin, cast.origin}, *direction * cast.max_distance);
}

std::optional<Aabb> swept_box(const ShapeCast& cast) {
    const std::optional<Vec3> direction = unit_direction(cast.origin, cast.direction, cast.max_distance);
    if (!direction.has_value() || !is_valid(cast.shape) || !is_finite(cast.rotation) || !is_unit(cast.rotation)) {
        return std::nullopt;
    }
    return swept(bounds_of(cast.shape, cast.origin, cast.rotation), *direction * cast.max_distance);
}

std::optional<CastHit> cast_ray(const BodyStore& store, const RayCast& cast, const QueryFilter& filter,
                                const PastScene* past) {
    const std::optional<Aabb> box = swept_box(cast);
    if (!box.has_value()) {
        return std::nullopt;
    }
    const Vec3 direction = normalize_or(cast.direction, {});
    return closest(store, candidates_in(store, *box, filter, past), filter, [&](const Placed& target) {
        return cast_ray_against(target, cast.origin, direction, cast.max_distance);
    });
}

std::optional<CastHit> cast_shape(const BodyStore& store, const ShapeCast& cast, const QueryFilter& filter,
                                  const PastScene* past) {
    const std::optional<Aabb> box = swept_box(cast);
    if (!box.has_value()) {
        return std::nullopt;
    }
    const Vec3 direction = normalize_or(cast.direction, {});
    const Placed moving{.shape = cast.shape, .center = cast.origin, .rotation = cast.rotation};
    return closest(store, candidates_in(store, *box, filter, past), filter, [&](const Placed& target) {
        return cast_shape_against(moving, target, direction, cast.max_distance);
    });
}

std::vector<Vec3> arc_directions(Vec3 forward, Vec3 up, float arc_degrees, std::uint32_t rays) {
    std::vector<Vec3> directions;
    if (!is_finite(forward) || !is_finite(up) || !is_finite(arc_degrees)) {
        return directions;
    }
    const Vec3 ahead = normalize_or(forward, {});
    const Vec3 axis = normalize_or(up, {});
    if (length_squared(ahead) == 0.0F || length_squared(axis) == 0.0F) {
        return directions;
    }
    const std::uint32_t count = std::max(rays, 1U);
    const float arc = coresdk_math::clamp(arc_degrees, 0.0F, 360.0F) * (std::numbers::pi_v<float> / 180.0F);
    directions.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        const float angle =
            count == 1 ? 0.0F : (-arc / 2.0F) + (arc * static_cast<float>(index) / static_cast<float>(count - 1));
        // Rodrigues' rotation.
        const coresdk_math::SineCosine turn = coresdk_math::sine_cosine(angle);
        const Vec3 turned = (ahead * turn.cosine_value) + (cross(axis, ahead) * turn.sine_value) +
                            (axis * (dot(axis, ahead) * (1.0F - turn.cosine_value)));
        directions.push_back(normalize_or(turned, {}));
    }
    return directions;
}

std::vector<CastHit> cast_arc(const BodyStore& store, const ArcCast& cast, const QueryFilter& filter) {
    std::vector<CastHit> hits;
    for (const Vec3 direction : arc_directions(cast.forward, cast.up, cast.arc_degrees, cast.rays)) {
        std::optional<CastHit> hit = cast_shape(store,
                                                {.shape = Shape::ball(cast.radius),
                                                 .origin = cast.origin,
                                                 .rotation = {},
                                                 .direction = direction,
                                                 .max_distance = cast.reach},
                                                filter);
        if (!hit.has_value()) {
            continue;
        }
        const auto known = std::ranges::lower_bound(hits, hit->key, {}, &CastHit::key);
        if (known == hits.end() || known->key != hit->key) {
            hits.insert(known, *std::move(hit));
        } else if (hit->distance < known->distance) {
            *known = *std::move(hit);
        }
    }
    return hits;
}

Vec3 travel_stopped_by_statics(const BodyStore& store, const MovingBody& body, Vec3 displacement) {
    Shape thinned = body.shape;
    if (thinned.type == ShapeType::Cuboid) {
        thinned.half = max_of(thinned.half - Vec3{ccd_skin, ccd_skin, ccd_skin}, thinned.half * 0.5F);
    } else {
        thinned.radius = max_of(thinned.radius - ccd_skin, thinned.radius * 0.5F);
    }
    const Placed moving{.shape = thinned, .center = body.center(), .rotation = body.rotation};
    Vec3 travel = displacement;
    for (int slide = 0;; ++slide) {
        const float distance = length(travel);
        const Vec3 direction = normalize_or(travel, {});
        if (distance <= 0.0F) {
            return travel;
        }
        const Aabb box = swept(bounds_of(thinned, moving.center, moving.rotation), travel);
        std::optional<ShapeHit> nearest;
        for (const Candidate& candidate : candidates_in(store, box, {.exclude = {}, .fixed_only = true})) {
            std::optional<ShapeHit> hit = cast_shape_against(moving, candidate.placed, direction, distance);
            // Distance 0 is a body it already overlaps: that contact owns it.
            if (hit.has_value() && hit->distance > 0.0F &&
                (!nearest.has_value() || hit->distance < nearest->distance) &&
                apply_seam_rule(store, candidate, {}, *hit)) {
                nearest = hit;
            }
        }
        if (!nearest.has_value()) {
            return travel;
        }
        const float safe = max_of(nearest->distance - ccd_skin, 0.0F);
        const float into = -dot(travel, nearest->normal);
        if (slide == ccd_slides || into <= 0.0F) {
            return direction * safe;
        }
        travel = travel + (nearest->normal * (into * (1.0F - (safe / distance))));
    }
}

}  // namespace retreat::engine_physics
