#include "segment.hpp"

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"

namespace retreat::engine_physics {
namespace {

using coresdk_math::abs_of;
using coresdk_math::clamp;
using coresdk_math::max_of;
using coresdk_math::min_of;
using coresdk_math::Vec3;

// Below this squared length a segment is a point.
constexpr float point_length_squared = 1e-12F;

[[nodiscard]] Vec3 clamp_to_box(Vec3 p, Vec3 half) {
    return {clamp(p.x, -half.x, half.x), clamp(p.y, -half.y, half.y), clamp(p.z, -half.z, half.z)};
}

// Liang-Barsky: does any part of the segment lie inside the box?
[[nodiscard]] bool segment_intersects_box(Vec3 p0, Vec3 p1, Vec3 half) {
    const Vec3 d = p1 - p0;
    float enter = 0.0F;
    float leave = 1.0F;
    for (int axis = 0; axis < 3; ++axis) {
        if (abs_of(d[axis]) < 1e-9F) {
            if (abs_of(p0[axis]) > half[axis]) {
                return false;
            }
            continue;
        }
        const float inverse = 1.0F / d[axis];
        float low = (-half[axis] - p0[axis]) * inverse;
        float high = (half[axis] - p0[axis]) * inverse;
        if (low > high) {
            const float swapped = low;
            low = high;
            high = swapped;
        }
        enter = max_of(enter, low);
        leave = min_of(leave, high);
        if (enter > leave) {
            return false;
        }
    }
    return true;
}

}  // namespace

Core core_of(const Placed& placed) {
    if (placed.shape.type == ShapeType::Capsule) {
        const Vec3 half = rotate(placed.rotation, {0.0F, placed.shape.half_height, 0.0F});
        return {.start = placed.center - half, .end = placed.center + half, .radius = placed.shape.radius};
    }
    return {.start = placed.center, .end = placed.center, .radius = placed.shape.radius};
}

ClosestPair closest_segment_segment(Vec3 p0, Vec3 p1, Vec3 q0, Vec3 q1) {
    const Vec3 d1 = p1 - p0;
    const Vec3 d2 = q1 - q0;
    const Vec3 r = p0 - q0;
    const float a = dot(d1, d1);
    const float e = dot(d2, d2);
    const float f = dot(d2, r);
    float s = 0.0F;
    float t = 0.0F;
    if (a <= point_length_squared) {
        t = e <= point_length_squared ? 0.0F : clamp(f / e, 0.0F, 1.0F);
    } else {
        const float c = dot(d1, r);
        if (e <= point_length_squared) {
            s = clamp(-c / a, 0.0F, 1.0F);
        } else {
            const float b = dot(d1, d2);
            const float denom = (a * e) - (b * b);
            s = denom > point_length_squared ? clamp(((b * f) - (c * e)) / denom, 0.0F, 1.0F) : 0.0F;
            t = ((b * s) + f) / e;
            if (t < 0.0F) {
                t = 0.0F;
                s = clamp(-c / a, 0.0F, 1.0F);
            } else if (t > 1.0F) {
                t = 1.0F;
                s = clamp((b - c) / a, 0.0F, 1.0F);
            }
        }
    }
    return {.first = p0 + (d1 * s), .second = q0 + (d2 * t)};
}

SegmentBox closest_segment_box(Vec3 p0, Vec3 p1, Vec3 half) {
    SegmentBox result;
    if (segment_intersects_box(p0, p1, half)) {
        result.intersects = true;
        return result;
    }
    // Apart, the closest pair is an end of the segment against the box, or the segment against one of the
    // box's 12 edges.
    float best = -1.0F;
    const auto consider = [&](Vec3 on_segment, Vec3 on_box) {
        const float distance = length_squared(on_segment - on_box);
        if (best < 0.0F || distance < best) {
            best = distance;
            result.on_segment = on_segment;
            result.on_box = on_box;
        }
    };
    consider(p0, clamp_to_box(p0, half));
    consider(p1, clamp_to_box(p1, half));
    for (int axis = 0; axis < 3; ++axis) {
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
            const ClosestPair pair = closest_segment_segment(p0, p1, from, to);
            consider(pair.first, pair.second);
        }
    }
    return result;
}

}  // namespace retreat::engine_physics
