// Closest points of segments and boxes, shared by the box, ball and capsule contacts (private to the library;
// casts in P4 use it too). A ball is a core segment of length zero, a capsule its axis segment, each plus a radius.
#pragma once

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_physics/contact.hpp"

namespace retreat::engine_physics {

struct Core {
    coresdk_math::Vec3 start;
    coresdk_math::Vec3 end;
    float radius = 0.0F;
};

// The core of a ball or capsule (not a cuboid).
[[nodiscard]] Core core_of(const Placed& placed);

struct ClosestPair {
    coresdk_math::Vec3 first;
    coresdk_math::Vec3 second;
};

[[nodiscard]] ClosestPair closest_segment_segment(coresdk_math::Vec3 p0, coresdk_math::Vec3 p1, coresdk_math::Vec3 q0,
                                                  coresdk_math::Vec3 q1);

// Closest points between a segment and a box, both in the box's local space. `intersects` is true when the
// segment passes through the box; the pair is then not set.
struct SegmentBox {
    bool intersects = false;
    coresdk_math::Vec3 on_segment;
    coresdk_math::Vec3 on_box;
};

[[nodiscard]] SegmentBox closest_segment_box(coresdk_math::Vec3 p0, coresdk_math::Vec3 p1, coresdk_math::Vec3 half);

}  // namespace retreat::engine_physics
