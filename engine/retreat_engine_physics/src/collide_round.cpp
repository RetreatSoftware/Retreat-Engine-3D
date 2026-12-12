// Contacts that involve a ball or capsule.

#include <cstddef>

#include "collide.hpp"
#include "internal_faces.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "segment.hpp"

namespace retreat::engine_physics {
namespace {

using coresdk_math::abs_of;
using coresdk_math::clamp;
using coresdk_math::inverse_rotate;
using coresdk_math::max_of;
using coresdk_math::min_of;
using coresdk_math::Vec3;

// A normal within this of a face's direction is that face's normal.
constexpr float face_snap = 0.999F;
// A normal whose external part is shorter than this points only out of internal faces.
constexpr float nothing_left = 1e-3F;

// The face of the box (local) nearest to a segment passing through it: the smallest push that clears it.
struct Face {
    int axis = 1;
    float sign = 1.0F;
    float depth = 0.0F;
};

[[nodiscard]] Face shallowest_face(Vec3 p0, Vec3 p1, Vec3 half, FaceMask internal) {
    Face best;
    bool have = false;
    for (int axis = 0; axis < 3; ++axis) {
        for (const float sign : {-1.0F, 1.0F}) {
            if ((internal & face_bit(axis, sign < 0.0F)) != 0) {
                continue;
            }
            const float depth = half[axis] - min_of(sign * p0[axis], sign * p1[axis]);
            if (!have || depth < best.depth) {
                have = true;
                best = {.axis = axis, .sign = sign, .depth = depth};
            }
        }
    }
    // A box with every face internal: any face will do, take the plain answer.
    return have ? best : shallowest_face(p0, p1, half, 0);
}

[[nodiscard]] Vec3 axis_vector(int axis, float sign) {
    return {axis == 0 ? sign : 0.0F, axis == 1 ? sign : 0.0F, axis == 2 ? sign : 0.0F};
}

// `normal` without its parts that leave internal faces (not renormalized).
[[nodiscard]] Vec3 external_part(Vec3 normal, FaceMask internal) {
    const auto keep = [&](int axis) {
        const float part = normal[axis];
        return (internal & face_bit(axis, part < 0.0F)) != 0 ? 0.0F : part;
    };
    return {keep(0), keep(1), keep(2)};
}

// Cuts the segment to the slabs of the box on the two axes beside `axis`.
[[nodiscard]] bool clip_to_face(Vec3& p0, Vec3& p1, Vec3 half, int axis) {
    float enter = 0.0F;
    float leave = 1.0F;
    const Vec3 d = p1 - p0;
    for (int other = 0; other < 3; ++other) {
        if (other == axis) {
            continue;
        }
        if (abs_of(d[other]) < 1e-9F) {
            if (abs_of(p0[other]) > half[other]) {
                return false;
            }
            continue;
        }
        const float inverse = 1.0F / d[other];
        const float low = (-half[other] - p0[other]) * inverse;
        const float high = (half[other] - p0[other]) * inverse;
        enter = max_of(enter, min_of(low, high));
        leave = min_of(leave, max_of(low, high));
    }
    if (enter > leave) {
        return false;
    }
    const Vec3 from = p0;
    p0 = from + (d * enter);
    p1 = from + (d * leave);
    return true;
}

void add_point(Manifold& out, Vec3 position, float separation, std::uint32_t feature) {
    out.points[static_cast<std::size_t>(out.count)] = {
        .position = position, .separation = separation, .feature = feature};
    ++out.count;
}

// Two points for capsules lying side by side, so they do not rock on one. Adds nothing when they are not
// parallel enough or do not overlap along their length.
void parallel_capsules(const Core& first, const Core& second, float margin, Manifold& out) {
    const Vec3 along = first.end - first.start;
    const Vec3 other = second.end - second.start;
    const float length_first = length_squared(along);
    const float length_second = length_squared(other);
    if (length_first < 1e-8F || length_second < 1e-8F ||
        length_squared(cross(along, other)) > 1e-6F * length_first * length_second) {
        return;
    }
    const float t0 = clamp(dot(second.start - first.start, along) / length_first, 0.0F, 1.0F);
    const float t1 = clamp(dot(second.end - first.start, along) / length_first, 0.0F, 1.0F);
    const float low = min_of(t0, t1);
    const float high = max_of(t0, t1);
    if (high - low < 1e-4F) {
        return;
    }
    std::uint32_t feature = 1;
    for (const float t : {low, high}) {
        const Vec3 on_first = first.start + (along * t);
        const ClosestPair pair = closest_segment_segment(on_first, on_first, second.start, second.end);
        const float separation = dot(pair.second - on_first, out.normal) - first.radius - second.radius;
        if (separation <= margin) {
            add_point(out, on_first + (out.normal * (first.radius + (separation * 0.5F))), separation, feature);
        }
        ++feature;
    }
}

}  // namespace

bool collide_box_round(const Placed& box, const Placed& round, float margin, FaceMask internal, Manifold& out) {
    const Vec3 half = box.shape.half;
    const Core core = core_of(round);
    const Vec3 p0 = inverse_rotate(box.rotation, core.start - box.center);
    const Vec3 p1 = inverse_rotate(box.rotation, core.end - box.center);
    const SegmentBox closest = closest_segment_box(p0, p1, half);
    Vec3 local_normal;
    float separation = 0.0F;  // of the closest points, along local_normal
    int face_axis = -1;
    float face_sign = 1.0F;
    if (closest.intersects) {
        const Face face = shallowest_face(p0, p1, half, internal);
        face_axis = face.axis;
        face_sign = face.sign;
        local_normal = axis_vector(face.axis, face.sign);
    } else {
        const Vec3 gap = closest.on_segment - closest.on_box;
        const float distance = length(gap);
        if (distance - core.radius > margin) {
            return false;
        }
        local_normal = normalize_or(gap, {0.0F, 1.0F, 0.0F});
        separation = distance - core.radius;
        if (internal != 0) {
            const Vec3 external = external_part(local_normal, internal);
            const float kept = length(external);
            if (kept < nothing_left) {
                return false;  // only the covered side is near: the neighbour has this contact
            }
            local_normal = external * (1.0F / kept);
            separation = dot(gap, local_normal) - core.radius;
        }
        for (int axis = 0; axis < 3; ++axis) {
            if (abs_of(local_normal[axis]) > face_snap) {
                face_axis = axis;
                face_sign = local_normal[axis] > 0.0F ? 1.0F : -1.0F;
            }
        }
    }
    // Midway between the box surface and the round surface along the normal.
    const auto world_point = [&](Vec3 on_core, Vec3 normal, float depth) {
        const Vec3 local = on_core - (normal * (core.radius + (depth * 0.5F)));
        return box.center + rotate(box.rotation, local);
    };
    if (face_axis >= 0) {
        // Resting on a face: up to two points (the clipped ends of the segment).
        const Vec3 face_normal = axis_vector(face_axis, face_sign);
        Vec3 from = p0;
        Vec3 to = p1;
        if (clip_to_face(from, to, half, face_axis)) {
            // The face is part of the feature: an impulse must not move to a contact on another face.
            const auto face_id = static_cast<std::uint32_t>((face_axis * 2) + (face_sign > 0.0F ? 1 : 0));
            std::uint32_t feature = (face_id << 8U) | 1U;
            std::uint32_t end_number = 1;
            for (const Vec3 end : {from, to}) {
                const float depth = (end[face_axis] * face_sign) - half[face_axis] - core.radius;
                const bool duplicate = end_number == 2 && length_squared(to - from) < 1e-8F;
                if (depth <= margin && !duplicate) {
                    add_point(out, world_point(end, face_normal, depth), depth, feature);
                }
                ++feature;
                ++end_number;
            }
        }
        if (out.count > 0) {
            local_normal = face_normal;
        }
    }
    if (out.count == 0) {
        if (closest.intersects) {
            return false;
        }
        // Past the face's edge: the true direction, not the snapped one.
        add_point(out, world_point(closest.on_segment, local_normal, separation), separation, 0);
    }
    out.normal = rotate(box.rotation, local_normal);
    return true;
}

bool collide_round_round(const Placed& a, const Placed& b, float margin, Manifold& out) {
    const Core first = core_of(a);
    const Core second = core_of(b);
    const ClosestPair pair = closest_segment_segment(first.start, first.end, second.start, second.end);
    const Vec3 gap = pair.second - pair.first;
    const float separation = length(gap) - first.radius - second.radius;
    if (separation > margin) {
        return false;
    }
    out.normal = normalize_or(gap, {0.0F, 1.0F, 0.0F});
    parallel_capsules(first, second, margin, out);
    if (out.count == 0) {
        add_point(out, pair.first + (out.normal * (first.radius + (separation * 0.5F))), separation, 0);
    }
    return true;
}

}  // namespace retreat::engine_physics
