#include "cast_shapes.hpp"

#include <cmath>
#include <cstddef>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_engine_physics/narrow_phase.hpp"
#include "retreat_engine_physics/query.hpp"
#include "segment.hpp"

namespace retreat::engine_physics {
namespace {

using coresdk_math::abs_of;
using coresdk_math::axes_of;
using coresdk_math::clamp;
using coresdk_math::inverse_rotate;
using coresdk_math::max_of;
using coresdk_math::min_of;
using coresdk_math::rotate;
using coresdk_math::Vec3;

// Below this squared length a segment is a point and a direction is parallel to an axis.
constexpr float tiny_squared = 1e-12F;
constexpr int max_advance_steps = 64;
// An advance that did not converge (a slow graze) still hits when it ended this close.
constexpr float graze_distance = 0.01F;
// How far apart surfaces may be for the contact point of a finished cast.
constexpr float contact_point_margin = 0.01F;
// Surfaces overlapping by no more than this only touch: the float error of a cast that stopped against one.
constexpr float penetration_slop = 2e-5F;
// A direction with no more than this part towards the target does not close on it.
constexpr float closing_tolerance = 1e-6F;

// True for a cast that starts against its target without overlapping it and does not move towards it: it can never
// get into a convex target, so it does not hit it (the Rust build's parry cast). `gap` is the distance of the
// surfaces, `outward` the direction from the target to the mover.
[[nodiscard]] bool touches_without_closing(float gap, Vec3 direction, Vec3 outward) {
    return gap >= -penetration_slop && dot(direction, outward) >= -closing_tolerance;
}

void keep_smaller(std::optional<float>& best, std::optional<float> t) {
    if (t.has_value() && (!best.has_value() || *t < *best)) {
        best = t;
    }
}

// Where a ray from `origin` first meets the sphere. The origin is outside it.
[[nodiscard]] std::optional<float> ray_sphere(Vec3 origin, Vec3 direction, Vec3 center, float radius) {
    const Vec3 m = origin - center;
    const float b = dot(m, direction);
    const float c = dot(m, m) - (radius * radius);
    if (b > 0.0F) {
        return std::nullopt;
    }
    const float discriminant = (b * b) - c;
    if (discriminant < 0.0F) {
        return std::nullopt;
    }
    return max_of(-b - std::sqrt(discriminant), 0.0F);
}

[[nodiscard]] Vec3 closest_on_segment(Vec3 point, Vec3 start, Vec3 end) {
    return closest_segment_segment(point, point, start, end).second;
}

// Where a ray first meets the capsule around the segment (start, end). The origin is outside it.
[[nodiscard]] std::optional<float> ray_capsule(Vec3 origin, Vec3 direction, Vec3 start, Vec3 end, float radius) {
    std::optional<float> best;
    const Vec3 axis = end - start;
    const float axis_length = length(axis);
    if (axis_length * axis_length > tiny_squared) {
        const Vec3 u = axis * (1.0F / axis_length);
        const Vec3 m = origin - start;
        const Vec3 m_across = m - (u * dot(m, u));
        const Vec3 d_across = direction - (u * dot(direction, u));
        const float a = dot(d_across, d_across);
        const float b = dot(m_across, d_across);
        const float c = dot(m_across, m_across) - (radius * radius);
        const float discriminant = (b * b) - (a * c);
        if (a > tiny_squared && discriminant >= 0.0F) {
            const float t = (-b - std::sqrt(discriminant)) / a;
            const float along = dot(m + (direction * t), u);
            if (t >= 0.0F && along >= 0.0F && along <= axis_length) {
                keep_smaller(best, t);
            }
        }
    }
    keep_smaller(best, ray_sphere(origin, direction, start, radius));
    keep_smaller(best, ray_sphere(origin, direction, end, radius));
    return best;
}

struct BoxEntry {
    float distance = 0.0F;
    Vec3 normal;  // local
};

// Slabs: where a ray from outside the box (local space) enters it.
[[nodiscard]] std::optional<BoxEntry> ray_box(Vec3 origin, Vec3 direction, Vec3 half) {
    float enter = -1.0F;
    float leave = 3.0e38F;
    Vec3 normal;
    for (int axis = 0; axis < 3; ++axis) {
        if (abs_of(direction[axis]) < 1e-9F) {
            if (abs_of(origin[axis]) > half[axis]) {
                return std::nullopt;
            }
            continue;
        }
        const float side = direction[axis] > 0.0F ? -1.0F : 1.0F;  // the face entered through
        const float near_t = ((side * half[axis]) - origin[axis]) / direction[axis];
        const float far_t = ((-side * half[axis]) - origin[axis]) / direction[axis];
        if (near_t > enter) {
            enter = near_t;
            normal = {axis == 0 ? side : 0.0F, axis == 1 ? side : 0.0F, axis == 2 ? side : 0.0F};
        }
        leave = min_of(leave, far_t);
    }
    if (enter > leave || leave < 0.0F) {
        return std::nullopt;
    }
    return BoxEntry{.distance = max_of(enter, 0.0F), .normal = normal};
}

[[nodiscard]] Vec3 clamp_to_box(Vec3 p, Vec3 half) {
    return {clamp(p.x, -half.x, half.x), clamp(p.y, -half.y, half.y), clamp(p.z, -half.z, half.z)};
}

// Where a ray (local space) first meets the box grown by `radius` with rounded edges: the union of three
// boxes (grown along one axis each) and the twelve edges as capsules. The origin is outside it.
[[nodiscard]] std::optional<float> ray_rounded_box(Vec3 origin, Vec3 direction, Vec3 half, float radius) {
    std::optional<float> best;
    for (int axis = 0; axis < 3; ++axis) {
        const Vec3 grown_half{half.x + (axis == 0 ? radius : 0.0F), half.y + (axis == 1 ? radius : 0.0F),
                              half.z + (axis == 2 ? radius : 0.0F)};
        if (const auto entry = ray_box(origin, direction, grown_half)) {
            keep_smaller(best, entry->distance);
        }
        for (int corner = 0; corner < 4; ++corner) {
            const float u = (corner & 1) != 0 ? 1.0F : -1.0F;
            const float v = (corner & 2) != 0 ? 1.0F : -1.0F;
            Vec3 from;
            Vec3 to;
            if (axis == 0) {
                from = {-half.x, u * half.y, v * half.z};
                to = {half.x, u * half.y, v * half.z};
            } else if (axis == 1) {
                from = {u * half.x, -half.y, v * half.z};
                to = {u * half.x, half.y, v * half.z};
            } else {
                from = {u * half.x, v * half.y, -half.z};
                to = {u * half.x, v * half.y, half.z};
            }
            keep_smaller(best, ray_capsule(origin, direction, from, to, radius));
        }
    }
    return best;
}

// The distance of two placed shapes (not two boxes), and the direction from the target to the mover.
struct Separation {
    float distance = 0.0F;
    Vec3 normal;
};

[[nodiscard]] Separation between_points(Vec3 on_mover, Vec3 on_target, float radii) {
    const Vec3 gap = on_mover - on_target;
    return {.distance = length(gap) - radii, .normal = normalize_or(gap, {0.0F, 1.0F, 0.0F})};
}

// The normal points from the box to the round shape.
[[nodiscard]] Separation box_against_round(const Placed& box, const Placed& round) {
    const Core core = core_of(round);
    const Vec3 start = inverse_rotate(box.rotation, core.start - box.center);
    const Vec3 end = inverse_rotate(box.rotation, core.end - box.center);
    const SegmentBox closest = closest_segment_box(start, end, box.shape.half);
    if (closest.intersects) {
        return {.distance = -1.0F, .normal = {0.0F, 1.0F, 0.0F}};
    }
    Separation result = between_points(closest.on_segment, closest.on_box, core.radius);
    result.normal = rotate(box.rotation, result.normal);
    return result;
}

[[nodiscard]] Separation separation(const Placed& moving, const Placed& target) {
    if (target.shape.type == ShapeType::Cuboid) {
        return box_against_round(target, moving);
    }
    if (moving.shape.type == ShapeType::Cuboid) {
        Separation result = box_against_round(moving, target);
        result.normal = -result.normal;
        return result;
    }
    const Core a = core_of(moving);
    const Core b = core_of(target);
    const ClosestPair closest = closest_segment_segment(a.start, a.end, b.start, b.end);
    return between_points(closest.first, closest.second, a.radius + b.radius);
}

// A finished cast: the point is the middle of the touching patch of the two shapes where they met. `normal`
// is taken from the contact when the cast has none of its own (it started overlapping).
[[nodiscard]] ShapeHit touch_of(const Placed& moving, const Placed& target, Vec3 direction, float distance,
                                Vec3 normal) {
    Placed there = moving;
    there.center = moving.center + (direction * distance);
    ShapeHit hit{.distance = distance, .point = there.center, .normal = normal};
    Manifold manifold;
    if (!collide(target, there, CollideInput{.margin = contact_point_margin}, manifold) || manifold.count == 0) {
        return hit;
    }
    Vec3 sum;
    for (int i = 0; i < manifold.count; ++i) {
        sum += manifold.points[static_cast<std::size_t>(i)].position;
    }
    hit.point = sum * (1.0F / static_cast<float>(manifold.count));
    if (length_squared(normal) == 0.0F) {
        hit.normal = manifold.normal;
    }
    return hit;
}

// A ball swept against any target: exact, since it is a ray against the target grown by the ball's radius.
[[nodiscard]] std::optional<ShapeHit> cast_ball_against(const Placed& moving, const Placed& target, Vec3 direction,
                                                        float max_distance) {
    const Vec3 origin = moving.center;
    const float radius = moving.shape.radius;
    std::optional<float> distance;
    if (target.shape.type == ShapeType::Cuboid) {
        const Vec3 local = inverse_rotate(target.rotation, origin - target.center);
        const Vec3 away = local - clamp_to_box(local, target.shape.half);  // zero with the center inside
        if (length(away) <= radius + touch_distance) {
            if (length_squared(away) > 0.0F &&
                touches_without_closing(length(away) - radius, direction,
                                        rotate(target.rotation, normalize_or(away, {})))) {
                return std::nullopt;
            }
            return touch_of(moving, target, direction, 0.0F, {});
        }
        distance = ray_rounded_box(local, inverse_rotate(target.rotation, direction), target.shape.half, radius);
    } else {
        const Core core = core_of(target);
        const float reach = core.radius + radius;
        const Vec3 away = origin - closest_on_segment(origin, core.start, core.end);
        if (length(away) <= reach + touch_distance) {
            if (touches_without_closing(length(away) - reach, direction, normalize_or(away, {}))) {
                return std::nullopt;
            }
            return touch_of(moving, target, direction, 0.0F, {});
        }
        distance = ray_capsule(origin, direction, core.start, core.end, reach);
    }
    if (!distance.has_value() || *distance > max_distance) {
        return std::nullopt;
    }
    const Vec3 center = origin + (direction * *distance);
    Vec3 on_core;
    if (target.shape.type == ShapeType::Cuboid) {
        const Vec3 local = inverse_rotate(target.rotation, center - target.center);
        on_core = target.center + rotate(target.rotation, clamp_to_box(local, target.shape.half));
    } else {
        const Core core = core_of(target);
        on_core = closest_on_segment(center, core.start, core.end);
    }
    const Vec3 normal = normalize_or(center - on_core, -direction);
    return ShapeHit{.distance = *distance, .point = center - (normal * radius), .normal = normal};
}

// Two boxes moving in a straight line: the separating axes do not turn, so each axis gives an exact interval
// of overlap and the hit is the latest entry (swept SAT).
[[nodiscard]] std::optional<ShapeHit> cast_box_against_box(const Placed& moving, const Placed& target, Vec3 direction,
                                                           float max_distance) {
    const coresdk_math::Axes a = axes_of(moving.rotation);
    const coresdk_math::Axes b = axes_of(target.rotation);
    const Vec3 offset = moving.center - target.center;
    float enter = 0.0F;
    float leave = 3.0e38F;
    Vec3 normal;
    const auto axis_allows = [&](Vec3 candidate) {
        const float squared = length_squared(candidate);
        if (squared < 1e-6F) {
            return true;  // parallel edges: the face axes cover it
        }
        const Vec3 axis = candidate * (1.0F / std::sqrt(squared));
        float reach = touch_distance;
        for (int i = 0; i < 3; ++i) {
            reach +=
                (abs_of(dot(a[i], axis)) * moving.shape.half[i]) + (abs_of(dot(b[i], axis)) * target.shape.half[i]);
        }
        const float start = dot(offset, axis);
        const float speed = dot(direction, axis);
        // An axis along which they do not overlap and do not close keeps them apart for the whole cast.
        const Vec3 side_of_start = start < 0.0F ? -axis : axis;
        if (touches_without_closing(abs_of(start) - (reach - touch_distance), direction, side_of_start)) {
            return false;
        }
        if (abs_of(speed) < 1e-9F) {
            return abs_of(start) <= reach;
        }
        const float side = speed > 0.0F ? -1.0F : 1.0F;  // the side of the target the mover comes from
        const float near_t = ((side * reach) - start) / speed;
        const float far_t = ((-side * reach) - start) / speed;
        if (near_t > enter) {
            enter = near_t;
            normal = axis * side;
        }
        leave = min_of(leave, far_t);
        return enter <= leave && leave >= 0.0F;
    };
    for (int i = 0; i < 3; ++i) {
        if (!axis_allows(a[i]) || !axis_allows(b[i])) {
            return std::nullopt;
        }
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            if (!axis_allows(cross(a[i], b[j]))) {
                return std::nullopt;
            }
        }
    }
    if (enter > max_distance) {
        return std::nullopt;
    }
    return touch_of(moving, target, direction, enter, normal);
}

// Conservative advancement: the distance of two convex shapes along a straight path is convex in the path
// length, so stepping by distance / closing speed never passes the hit. For the pairs with a capsule.
[[nodiscard]] std::optional<ShapeHit> advance(const Placed& moving, const Placed& target, Vec3 direction,
                                              float max_distance) {
    Placed here = moving;
    float travelled = 0.0F;
    for (int step = 0; step < max_advance_steps; ++step) {
        here.center = moving.center + (direction * travelled);
        const Separation gap = separation(here, target);
        if (gap.distance <= touch_distance) {
            if (step == 0 && touches_without_closing(gap.distance, direction, gap.normal)) {
                return std::nullopt;
            }
            return touch_of(moving, target, direction, travelled, travelled > 0.0F ? gap.normal : Vec3{});
        }
        const float closing = -dot(direction, gap.normal);
        if (closing <= 1e-6F) {
            return std::nullopt;
        }
        travelled += gap.distance / closing;
        if (travelled > max_distance) {
            return std::nullopt;
        }
    }
    here.center = moving.center + (direction * travelled);
    const Separation gap = separation(here, target);
    if (gap.distance > graze_distance) {
        return std::nullopt;
    }
    return touch_of(moving, target, direction, travelled, gap.normal);
}

}  // namespace

std::optional<ShapeHit> cast_ray_against(const Placed& target, Vec3 origin, Vec3 direction, float max_distance) {
    const ShapeHit inside{.distance = 0.0F, .point = origin, .normal = {}};
    if (target.shape.type == ShapeType::Cuboid) {
        const Vec3 half = target.shape.half;
        const Vec3 local = inverse_rotate(target.rotation, origin - target.center);
        if (abs_of(local.x) <= half.x && abs_of(local.y) <= half.y && abs_of(local.z) <= half.z) {
            return inside;
        }
        const auto entry = ray_box(local, inverse_rotate(target.rotation, direction), half);
        if (!entry.has_value() || entry->distance > max_distance) {
            return std::nullopt;
        }
        return ShapeHit{.distance = entry->distance,
                        .point = origin + (direction * entry->distance),
                        .normal = rotate(target.rotation, entry->normal)};
    }
    const Core core = core_of(target);
    if (length(origin - closest_on_segment(origin, core.start, core.end)) <= core.radius) {
        return inside;
    }
    const auto distance = ray_capsule(origin, direction, core.start, core.end, core.radius);
    if (!distance.has_value() || *distance > max_distance) {
        return std::nullopt;
    }
    const Vec3 point = origin + (direction * *distance);
    return ShapeHit{.distance = *distance,
                    .point = point,
                    .normal = normalize_or(point - closest_on_segment(point, core.start, core.end), -direction)};
}

std::optional<ShapeHit> cast_shape_against(const Placed& moving, const Placed& target, Vec3 direction,
                                           float max_distance) {
    if (moving.shape.type == ShapeType::Ball) {
        return cast_ball_against(moving, target, direction, max_distance);
    }
    if (target.shape.type == ShapeType::Ball) {
        // The same meeting seen from the mover: the target ball swept backwards against it (exact).
        const auto reversed = cast_ball_against(target, moving, -direction, max_distance);
        if (!reversed.has_value()) {
            return std::nullopt;
        }
        const Vec3 normal = reversed->distance > 0.0F ? -reversed->normal : Vec3{};
        return touch_of(moving, target, direction, reversed->distance, normal);
    }
    if (moving.shape.type == ShapeType::Cuboid && target.shape.type == ShapeType::Cuboid) {
        return cast_box_against_box(moving, target, direction, max_distance);
    }
    return advance(moving, target, direction, max_distance);
}

}  // namespace retreat::engine_physics
