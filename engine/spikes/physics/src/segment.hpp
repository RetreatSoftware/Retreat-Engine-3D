#pragma once

// Closest points of segments and boxes, shared by the box, ball and capsule contacts.

#include "retreat_engine_physics_spike/collision.hpp"

namespace retreat::physics {

/// A ball (both ends equal) or an upright-in-local-space capsule as a core segment plus radius.
struct Core {
    Vec3 start;
    Vec3 end;
    float radius = 0;
};

inline Core core_of(const Placed& placed) {
    if (placed.shape.type == ShapeType::Capsule) {
        const Vec3 half = rotate(placed.rotation, {0.0F, placed.shape.half_height, 0.0F});
        return {placed.center - half, placed.center + half, placed.shape.radius};
    }
    return {placed.center, placed.center, placed.shape.radius};
}

struct ClosestPair {
    Vec3 first;
    Vec3 second;
};

ClosestPair closest_segment_segment(Vec3 p0, Vec3 p1, Vec3 q0, Vec3 q1);

/// Closest points between a segment and a box, both in the box's local space. `intersects` is
/// true when the segment passes through the box; the pair is then not set.
struct SegmentBox {
    bool intersects = false;
    Vec3 on_segment;
    Vec3 on_box;
};
SegmentBox closest_segment_box(Vec3 p0, Vec3 p1, Vec3 half);

}  // namespace retreat::physics
