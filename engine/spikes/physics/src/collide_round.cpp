// Contacts that involve a ball or capsule, and the distance query used by casts.

#include "collide_box.hpp"
#include "segment.hpp"

namespace retreat::physics {
namespace {

// The face of the box (local) nearest to an inside point: axis and sign.
struct Face {
    int axis = 1;
    float sign = 1.0F;
    float depth = 0.0F;  // distance from the point to that face
};

// For a segment passing through the box: the face that needs the smallest push to clear it.
Face shallowest_face(Vec3 p0, Vec3 p1, Vec3 half) {
    Face best;
    bool have = false;
    for (int axis = 0; axis < 3; ++axis) {
        for (const float sign : {-1.0F, 1.0F}) {
            const float depth = half[axis] - min_of(sign * p0[axis], sign * p1[axis]);
            if (!have || depth < best.depth) {
                have = true;
                best = {.axis = axis, .sign = sign, .depth = depth};
            }
        }
    }
    return best;
}

Vec3 axis_vector(int axis, float sign) {
    return {axis == 0 ? sign : 0.0F, axis == 1 ? sign : 0.0F, axis == 2 ? sign : 0.0F};
}

// Cuts the segment to the slabs of the box on the two axes beside `axis`.
bool clip_to_face(Vec3& p0, Vec3& p1, Vec3 half, int axis) {
    float enter = 0.0F;
    float leave = 1.0F;
    const Vec3 d = p1 - p0;
    for (int other = 0; other < 3; ++other) {
        if (other == axis) {
            continue;
        }
        if (std::fabs(d[other]) < 1e-9F) {
            if (std::fabs(p0[other]) > half[other]) {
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

}  // namespace

// Box (A) against a ball or capsule (B); the normal points from the box to the round shape.
bool collide_box_round(const Placed& box, const Placed& round, float margin, Manifold& out) {
    const Vec3 half = box.shape.half;
    const Core core = core_of(round);
    const Vec3 p0 = inverse_rotate(box.rotation, core.start - box.center);
    const Vec3 p1 = inverse_rotate(box.rotation, core.end - box.center);
    const SegmentBox closest = closest_segment_box(p0, p1, half);
    Vec3 local_normal;
    int face_axis = -1;
    float face_sign = 1.0F;
    if (closest.intersects) {
        const Face face = shallowest_face(p0, p1, half);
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
        for (int axis = 0; axis < 3; ++axis) {
            if (std::fabs(local_normal[axis]) > 0.999F) {
                face_axis = axis;
                face_sign = local_normal[axis] > 0.0F ? 1.0F : -1.0F;
                local_normal = axis_vector(axis, face_sign);
            }
        }
    }
    out.normal = rotate(box.rotation, local_normal);
    const auto world_point = [&](Vec3 on_core, float separation) {
        // Midway between the box surface and the round surface along the normal.
        const Vec3 local = on_core - (local_normal * (core.radius + (separation * 0.5F)));
        return box.center + rotate(box.rotation, local);
    };
    if (face_axis >= 0) {
        // Resting on a face: up to two points (the clipped ends of the segment).
        Vec3 from = p0;
        Vec3 to = p1;
        if (clip_to_face(from, to, half, face_axis)) {
            std::uint32_t feature = 1;
            for (const Vec3 end : {from, to}) {
                const float separation = (end[face_axis] * face_sign) - half[face_axis] - core.radius;
                const bool duplicate = feature == 2 && length_squared(to - from) < 1e-8F;
                if (separation <= margin && !duplicate) {
                    add_point(out, world_point(end, separation), separation, feature);
                }
                ++feature;
            }
        }
    }
    if (out.count == 0) {
        if (closest.intersects) {
            return false;
        }
        const float separation = length(closest.on_segment - closest.on_box) - core.radius;
        add_point(out, world_point(closest.on_segment, separation), separation, 0);
    }
    return true;
}

// Two balls or capsules; the normal points from A to B.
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
    add_point(out, pair.first + (out.normal * (first.radius + (separation * 0.5F))), separation, 0);
    return true;
}

Separation separation_between(const Placed& moving, const Placed& target) {
    const Core core = core_of(moving);
    if (target.shape.type != ShapeType::Cuboid) {
        const Core other = core_of(target);
        const ClosestPair pair = closest_segment_segment(core.start, core.end, other.start, other.end);
        const Vec3 normal = normalize_or(pair.first - pair.second, {0.0F, 1.0F, 0.0F});
        return {.distance = length(pair.first - pair.second) - core.radius - other.radius,
                .normal = normal,
                .point = pair.second + (normal * other.radius)};
    }
    const Vec3 half = target.shape.half;
    const Vec3 p0 = inverse_rotate(target.rotation, core.start - target.center);
    const Vec3 p1 = inverse_rotate(target.rotation, core.end - target.center);
    const SegmentBox closest = closest_segment_box(p0, p1, half);
    if (closest.intersects) {
        const Face face = shallowest_face(p0, p1, half);
        const Vec3 normal = rotate(target.rotation, axis_vector(face.axis, face.sign));
        return {.distance = -face.depth - core.radius, .normal = normal, .point = moving.center};
    }
    const Vec3 gap = closest.on_segment - closest.on_box;
    return {.distance = length(gap) - core.radius,
            .normal = rotate(target.rotation, normalize_or(gap, {0.0F, 1.0F, 0.0F})),
            .point = target.center + rotate(target.rotation, closest.on_box)};
}

}  // namespace retreat::physics
