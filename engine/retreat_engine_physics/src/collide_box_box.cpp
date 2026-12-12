// Box against box: separating axis test (15 axes), then face clipping or edge-edge.

#include <array>
#include <cstddef>
#include <utility>

#include "collide.hpp"
#include "internal_faces.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "segment.hpp"

namespace retreat::engine_physics {
namespace {

using coresdk_math::abs_of;
using coresdk_math::Axes;
using coresdk_math::axes_of;
using coresdk_math::inverse_rotate;
using coresdk_math::Vec3;

struct Box {
    Vec3 center;
    Axes axes;
    Vec3 half;
};

[[nodiscard]] Box box_of(const Placed& placed) {
    return {.center = placed.center, .axes = axes_of(placed.rotation), .half = placed.shape.half};
}

[[nodiscard]] float projected_radius(const Box& box, Vec3 axis) {
    return (abs_of(dot(box.axes.x, axis)) * box.half.x) + (abs_of(dot(box.axes.y, axis)) * box.half.y) +
           (abs_of(dot(box.axes.z, axis)) * box.half.z);
}

// Axis ids: 0-2 faces of A, 3-5 faces of B, 6-14 edge pairs (6 + 3 * edge of A + edge of B).
constexpr int face_axes = 6;
constexpr int total_axes = 15;
constexpr std::uint8_t flipped_bit = 0x80;
// An edge axis must beat the best face axis by this much; a new axis must beat the last one.
constexpr float edge_penalty = 0.005F;
constexpr float face_b_penalty = 0.001F;
constexpr float hysteresis = 0.001F;
// Edges closer to parallel than this give no usable cross product.
constexpr float parallel_edges = 1e-3F;
// A closest point nearer than this (as a fraction) to an end of its edge means the edges do not cross.
constexpr float edge_end = 1e-4F;
// The reference face is clipped this much wider, so the corners of aligned boxes keep their feature ids (and so
// their warm start) while they jitter.
constexpr float clip_tolerance = 0.002F;

struct AxisResult {
    bool valid = false;
    bool allowed = false;  // false when it leans into an internal face of B
    bool flipped = false;  // points against the canonical direction
    float separation = 0.0F;
    Vec3 axis;  // points from A towards B
};

[[nodiscard]] AxisResult test_axis(const Box& a, const Box& b, int id) {
    Vec3 axis;
    if (id < 3) {
        axis = a.axes[id];
    } else if (id < face_axes) {
        axis = b.axes[id - 3];
    } else {
        const Vec3 product = cross(a.axes[(id - face_axes) / 3], b.axes[(id - face_axes) % 3]);
        const float len = length(product);
        if (len < parallel_edges) {  // parallel edges: no new direction
            return {};
        }
        axis = product * (1.0F / len);
    }
    const Vec3 offset = b.center - a.center;
    const bool flipped = dot(axis, offset) < 0.0F;
    if (flipped) {
        axis = -axis;
    }
    return {.valid = true,
            .allowed = true,
            .flipped = flipped,
            .separation = dot(offset, axis) - projected_radius(a, axis) - projected_radius(b, axis),
            .axis = axis};
}

using AxisResults = std::array<AxisResult, total_axes>;

[[nodiscard]] const AxisResult& at_axis(const AxisResults& axes, int id) {
    return axes[static_cast<std::size_t>(id)];
}

// Penalties make faces win over edges, and A's faces over B's, unless clearly worse.
[[nodiscard]] float score(const AxisResults& axes, int id) {
    const float penalty = id < 3 ? 0.0F : (id < face_axes ? face_b_penalty : edge_penalty);
    return at_axis(axes, id).separation - penalty;
}

// The best allowed axis among the first `limit`, or -1. Ties go to the lower id.
[[nodiscard]] int best_axis(const AxisResults& axes, int limit) {
    int best = -1;
    for (int id = 0; id < limit; ++id) {
        if (at_axis(axes, id).allowed && (best < 0 || score(axes, id) > score(axes, best))) {
            best = id;
        }
    }
    return best;
}

// `best`, unless the pair's last axis is still allowed, points the same way and is as good within the hysteresis.
[[nodiscard]] int keep_previous(const AxisResults& axes, int best, std::uint8_t previous_axis) {
    if (previous_axis == no_axis) {
        return best;
    }
    const int previous = previous_axis & ~flipped_bit;
    const bool was_flipped = (previous_axis & flipped_bit) != 0;
    const bool usable =
        previous < total_axes && at_axis(axes, previous).allowed && at_axis(axes, previous).flipped == was_flipped;
    return usable && score(axes, previous) >= score(axes, best) - hysteresis ? previous : best;
}

[[nodiscard]] std::uint8_t stored_axis(const AxisResults& axes, int id) {
    return static_cast<std::uint8_t>(id | (at_axis(axes, id).flipped ? flipped_bit : 0));
}

struct Vertex {
    Vec3 position;
    std::uint32_t in_edge = 0;   // the edge arriving here
    std::uint32_t out_edge = 0;  // the edge leaving: incident face edges 0-3, clip planes 4-7
};

struct Polygon {
    std::array<Vertex, 8> vertices{};
    int count = 0;
    void add(const Vertex& v) {
        if (std::cmp_less(count, vertices.size())) {
            vertices[static_cast<std::size_t>(count++)] = v;
        }
    }
};

// Keeps the part of the polygon with dot(p, normal) <= offset.
[[nodiscard]] Polygon clip(const Polygon& input, Vec3 normal, float offset, std::uint32_t plane) {
    Polygon output;
    for (int i = 0; i < input.count; ++i) {
        const Vertex& from = input.vertices[static_cast<std::size_t>(i)];
        const Vertex& to = input.vertices[static_cast<std::size_t>((i + 1) % input.count)];
        const float d0 = dot(from.position, normal) - offset;
        const float d1 = dot(to.position, normal) - offset;
        if (d0 <= 0.0F) {
            output.add(from);
        }
        if ((d0 < 0.0F && d1 > 0.0F) || (d0 > 0.0F && d1 < 0.0F)) {
            const Vec3 p = from.position + ((to.position - from.position) * (d0 / (d0 - d1)));
            if (d0 < 0.0F) {  // leaving: arrived along the edge, now follow the plane
                output.add({.position = p, .in_edge = from.out_edge, .out_edge = 4 + plane});
            } else {  // entering: came along the plane, now follow the edge
                output.add({.position = p, .in_edge = 4 + plane, .out_edge = from.out_edge});
            }
        }
    }
    return output;
}

// Which of the 4 points to keep when there are more: deepest, farthest from it, then the points that widen the
// area most on each side. Ties go to the lower index.
void reduce(const std::array<ContactPoint, 8>& found, int count, Vec3 normal, Manifold& out) {
    if (count <= max_contact_points) {
        for (int i = 0; i < count; ++i) {
            out.points[static_cast<std::size_t>(i)] = found[static_cast<std::size_t>(i)];
        }
        out.count = count;
        return;
    }
    const auto at = [&](int i) -> const ContactPoint& { return found[static_cast<std::size_t>(i)]; };
    int first = 0;
    for (int i = 1; i < count; ++i) {
        first = at(i).separation < at(first).separation ? i : first;
    }
    int second = first == 0 ? 1 : 0;
    for (int i = 0; i < count; ++i) {
        const bool farther = length_squared(at(i).position - at(first).position) >
                             length_squared(at(second).position - at(first).position);
        second = i != first && farther ? i : second;
    }
    const Vec3 line = at(second).position - at(first).position;
    int third = -1;
    int fourth = -1;
    float most = 0.0F;
    float least = 0.0F;
    for (int i = 0; i < count; ++i) {
        const float area = dot(cross(line, at(i).position - at(first).position), normal);
        if (area > most) {
            most = area;
            third = i;
        }
        if (area < least) {
            least = area;
            fourth = i;
        }
    }
    for (const int index : {first, second, third, fourth}) {
        if (index >= 0) {
            out.points[static_cast<std::size_t>(out.count++)] = at(index);
        }
    }
}

struct FaceContact {
    int axis = 0;  // the reference box's face axis
    Vec3 normal;   // out of the reference box towards the incident box
    float margin = 0.0F;
    std::uint32_t tag = 0;    // bits 16 and up of every feature
    bool keep_corner = true;  // when clipping leaves nothing, keep the deepest corner
};

// The reference box owns the separating face; the incident box's closest face is clipped to it.
void face_contact(const Box& reference, const Box& incident, const FaceContact& face, Manifold& out) {
    const Vec3 normal = face.normal;
    int incident_axis = 0;
    for (int i = 1; i < 3; ++i) {
        if (abs_of(dot(incident.axes[i], normal)) > abs_of(dot(incident.axes[incident_axis], normal))) {
            incident_axis = i;
        }
    }
    const float sign = dot(incident.axes[incident_axis], normal) > 0.0F ? -1.0F : 1.0F;
    const Vec3 face_center = incident.center + (incident.axes[incident_axis] * (sign * incident.half[incident_axis]));
    const int u = (incident_axis + 1) % 3;
    const int v = (incident_axis + 2) % 3;
    const Vec3 du = incident.axes[u] * incident.half[u];
    const Vec3 dv = incident.axes[v] * incident.half[v];
    Polygon polygon;
    polygon.add({.position = face_center + du + dv, .in_edge = 3, .out_edge = 0});
    polygon.add({.position = face_center - du + dv, .in_edge = 0, .out_edge = 1});
    polygon.add({.position = face_center - du - dv, .in_edge = 1, .out_edge = 2});
    polygon.add({.position = face_center + du - dv, .in_edge = 2, .out_edge = 3});
    std::uint32_t plane = 0;
    for (const int side : {(face.axis + 1) % 3, (face.axis + 2) % 3}) {
        for (const float direction : {1.0F, -1.0F}) {
            const Vec3 plane_normal = reference.axes[side] * direction;
            polygon = clip(polygon, plane_normal,
                           dot(reference.center, plane_normal) + reference.half[side] + clip_tolerance, plane++);
        }
    }
    const float face_offset = dot(reference.center, normal) + reference.half[face.axis];
    const std::uint32_t face_tag =
        face.tag | (static_cast<std::uint32_t>((incident_axis * 2) + (sign > 0.0F ? 1 : 0)) << 12U);
    std::array<ContactPoint, 8> found{};
    int count = 0;
    for (int i = 0; i < polygon.count; ++i) {
        const Vertex& vertex = polygon.vertices[static_cast<std::size_t>(i)];
        const float separation = dot(vertex.position, normal) - face_offset;
        if (separation <= face.margin) {
            found[static_cast<std::size_t>(count++)] = {.position = vertex.position - (normal * (separation * 0.5F)),
                                                        .separation = separation,
                                                        .feature = face_tag | (vertex.in_edge << 4U) | vertex.out_edge};
        }
    }
    if (count == 0 && face.keep_corner) {
        // No axis separates the boxes, yet clipping left nothing: keep the incident box's deepest corner so the
        // contact is not lost.
        Vec3 corner = incident.center;
        for (int i = 0; i < 3; ++i) {
            const float side_sign = dot(incident.axes[i], normal) > 0.0F ? -1.0F : 1.0F;
            corner += incident.axes[i] * (side_sign * incident.half[i]);
        }
        const float separation = dot(corner, normal) - face_offset;
        if (separation <= face.margin) {
            found[0] = {.position = corner - (normal * (separation * 0.5F)),
                        .separation = separation,
                        .feature = face_tag | 0x88U};
            count = 1;
        }
    }
    reduce(found, count, normal, out);
}

struct Edge {
    Vec3 from;
    Vec3 to;
    std::uint32_t id = 0;
};

// The edge of the box along `edge_axis` that is farthest in `direction`.
[[nodiscard]] Edge support_edge(const Box& box, int edge_axis, Vec3 direction) {
    Vec3 middle = box.center;
    std::uint32_t id = 0;
    for (int i = 1; i < 3; ++i) {
        const int side = (edge_axis + i) % 3;
        const float sign = dot(box.axes[side], direction) >= 0.0F ? 1.0F : -1.0F;
        middle += box.axes[side] * (sign * box.half[side]);
        id = (id << 1U) | (sign > 0.0F ? 1U : 0U);
    }
    const Vec3 half = box.axes[edge_axis] * box.half[edge_axis];
    return {.from = middle - half, .to = middle + half, .id = id};
}

[[nodiscard]] bool is_inside_edge(const Edge& edge, Vec3 point) {
    const Vec3 along = edge.to - edge.from;
    const float fraction = dot(point - edge.from, along) / length_squared(along);
    return fraction > edge_end && fraction < 1.0F - edge_end;
}

// The one point of two crossing edges; false when the closest points are at an end (the edges do not cross, a
// face contact describes the pair).
[[nodiscard]] bool edge_contact(const Box& a, const Box& b, int id, std::uint8_t axis, Vec3 normal, Manifold& out) {
    const Edge first = support_edge(a, (id - face_axes) / 3, normal);
    const Edge second = support_edge(b, (id - face_axes) % 3, -normal);
    const ClosestPair pair = closest_segment_segment(first.from, first.to, second.from, second.to);
    if (!is_inside_edge(first, pair.first) || !is_inside_edge(second, pair.second)) {
        return false;
    }
    out.points[0] = {.position = (pair.first + pair.second) * 0.5F,
                     .separation = dot(pair.second - pair.first, normal),
                     .feature = (static_cast<std::uint32_t>(axis) << 16U) | (first.id << 4U) | second.id};
    out.count = 1;
    return true;
}

}  // namespace

bool collide_box_box(const Placed& first, const Placed& second, const CollideInput& input, Manifold& out) {
    const Box a = box_of(first);
    const Box b = box_of(second);
    AxisResults axes{};
    float widest = 0.0F;  // the largest separation of any axis
    for (int id = 0; id < total_axes; ++id) {
        AxisResult& result = axes[static_cast<std::size_t>(id)];
        result = test_axis(a, b, id);
        if (!result.valid) {
            continue;
        }
        if (result.separation > input.margin) {
            return false;
        }
        widest = id == 0 ? result.separation : coresdk_math::max_of(widest, result.separation);
        // Judged by direction, not by id: A's own faces can lean into B's internal side too.
        result.allowed =
            input.second_internal == 0 ||
            !leans_into_internal_face(inverse_rotate(second.rotation, -result.axis), input.second_internal);
    }
    if (best_axis(axes, total_axes) < 0) {
        // Everything leans into an internal face (deep inside a filled block): take the plain answer.
        for (AxisResult& result : axes) {
            result.allowed = result.valid;
        }
    }
    int best = keep_previous(axes, best_axis(axes, total_axes), input.previous_axis);
    if (best >= face_axes) {
        const Vec3 normal = at_axis(axes, best).axis;
        if (edge_contact(a, b, best, stored_axis(axes, best), normal, out)) {
            out.normal = normal;
            out.axis = stored_axis(axes, best);
            return out.points[0].separation <= input.margin;
        }
        best = best_axis(axes, face_axes);
        if (best < 0) {
            return false;
        }
    }
    const Vec3 normal = at_axis(axes, best).axis;
    out.normal = normal;
    out.axis = stored_axis(axes, best);
    const FaceContact face{.axis = best % 3,
                           .normal = best < 3 ? normal : -normal,
                           .margin = input.margin,
                           .tag = static_cast<std::uint32_t>(out.axis) << 16U,
                           // At a seam a box beside an internal face must get no contact, not a made-up corner: the
                           // neighbour has it.
                           .keep_corner = input.second_internal == 0 || widest <= 0.0F};
    if (best < 3) {
        face_contact(a, b, face, out);
    } else {
        face_contact(b, a, face, out);
    }
    return out.count > 0;
}

}  // namespace retreat::engine_physics
