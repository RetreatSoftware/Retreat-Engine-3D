// Box against box: separating axis test (15 axes), then face clipping or edge-edge.

#include <array>
#include <utility>

#include "collide_box.hpp"
#include "segment.hpp"

namespace retreat::physics {
namespace {

struct Box {
    Vec3 center;
    Axes axes;
    Vec3 half;
};

Box box_of(const Placed& placed) {
    return {.center = placed.center, .axes = axes_of(placed.rotation), .half = placed.shape.half};
}

float projected_radius(const Box& box, Vec3 axis) {
    return (std::fabs(dot(box.axes.x, axis)) * box.half.x) + (std::fabs(dot(box.axes.y, axis)) * box.half.y) +
           (std::fabs(dot(box.axes.z, axis)) * box.half.z);
}

// Axis ids: 0-2 faces of A, 3-5 faces of B, 6-14 edge pairs (6 + 3 * edge of A + edge of B).
constexpr int face_axes = 6;
constexpr int total_axes = 15;
// An edge axis must beat the best face axis by this much; a new axis must beat the last one.
constexpr float edge_penalty = 0.005F;
constexpr float face_b_penalty = 0.001F;
constexpr float hysteresis = 0.001F;

struct AxisResult {
    bool valid = false;
    float separation = 0;
    Vec3 axis;  // points from A towards B
};

AxisResult test_axis(const Box& a, const Box& b, int id) {
    Vec3 axis;
    if (id < 3) {
        axis = a.axes[id];
    } else if (id < face_axes) {
        axis = b.axes[id - 3];
    } else {
        const Vec3 product = cross(a.axes[(id - face_axes) / 3], b.axes[(id - face_axes) % 3]);
        const float len = length(product);
        if (len < 1e-4F) {  // parallel edges: no new direction
            return {};
        }
        axis = product * (1.0F / len);
    }
    const Vec3 offset = b.center - a.center;
    if (dot(axis, offset) < 0.0F) {
        axis = -axis;
    }
    return {.valid = true,
            .separation = dot(offset, axis) - projected_radius(a, axis) - projected_radius(b, axis),
            .axis = axis};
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
Polygon clip(const Polygon& input, Vec3 normal, float offset, std::uint32_t plane) {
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

// Which of the 4 points to keep when there are more: deepest, farthest from it, then the points
// that widen the area most on each side. Ties go to the lower index.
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

// The reference box owns the separating face; the incident box's closest face is clipped to it.
void face_contact(const Box& reference, const Box& incident, int axis, Vec3 normal, float margin, std::uint32_t tag,
                  Manifold& out) {
    int incident_axis = 0;
    for (int i = 1; i < 3; ++i) {
        if (std::fabs(dot(incident.axes[i], normal)) > std::fabs(dot(incident.axes[incident_axis], normal))) {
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
    const int s = (axis + 1) % 3;
    const int t = (axis + 2) % 3;
    std::uint32_t plane = 0;
    for (const int side : {s, t}) {
        for (const float direction : {1.0F, -1.0F}) {
            const Vec3 plane_normal = reference.axes[side] * direction;
            polygon = clip(polygon, plane_normal, dot(reference.center, plane_normal) + reference.half[side], plane++);
        }
    }
    const float face_offset = dot(reference.center, normal) + reference.half[axis];
    const std::uint32_t face_tag =
        (tag << 16) | (static_cast<std::uint32_t>((incident_axis * 2) + (sign > 0.0F ? 1 : 0)) << 12);
    std::array<ContactPoint, 8> found{};
    int count = 0;
    for (int i = 0; i < polygon.count; ++i) {
        const Vertex& vertex = polygon.vertices[static_cast<std::size_t>(i)];
        const float separation = dot(vertex.position, normal) - face_offset;
        if (separation <= margin) {
            found[static_cast<std::size_t>(count++)] = {.position = vertex.position - (normal * (separation * 0.5F)),
                                                        .separation = separation,
                                                        .feature = face_tag | (vertex.in_edge << 4) | vertex.out_edge};
        }
    }
    if (count == 0) {
        // No axis separates the boxes, yet clipping left nothing: keep the incident box's
        // deepest corner so the contact is not lost.
        Vec3 corner = incident.center;
        for (int i = 0; i < 3; ++i) {
            const float side_sign = dot(incident.axes[i], normal) > 0.0F ? -1.0F : 1.0F;
            corner += incident.axes[i] * (side_sign * incident.half[i]);
        }
        const float separation = dot(corner, normal) - face_offset;
        if (separation <= margin) {
            found[0] = {.position = corner - (normal * (separation * 0.5F)),
                        .separation = separation,
                        .feature = face_tag | 0x88U};
            count = 1;
        }
    }
    reduce(found, count, normal, out);
}

// The edge of the box along `edge_axis` that is farthest in `direction`.
std::uint32_t support_edge(const Box& box, int edge_axis, Vec3 direction, Vec3& from, Vec3& to) {
    Vec3 middle = box.center;
    std::uint32_t id = 0;
    for (int i = 1; i < 3; ++i) {
        const int side = (edge_axis + i) % 3;
        const float sign = dot(box.axes[side], direction) >= 0.0F ? 1.0F : -1.0F;
        middle += box.axes[side] * (sign * box.half[side]);
        id = (id << 1) | (sign > 0.0F ? 1U : 0U);
    }
    from = middle - (box.axes[edge_axis] * box.half[edge_axis]);
    to = middle + (box.axes[edge_axis] * box.half[edge_axis]);
    return id;
}

}  // namespace

bool collide_box_box(const Placed& first, const Placed& second, float margin, std::uint8_t previous_axis,
                     Manifold& out) {
    const Box a = box_of(first);
    const Box b = box_of(second);
    std::array<AxisResult, total_axes> axes{};
    for (int id = 0; id < total_axes; ++id) {
        axes[static_cast<std::size_t>(id)] = test_axis(a, b, id);
        if (axes[static_cast<std::size_t>(id)].valid && axes[static_cast<std::size_t>(id)].separation > margin) {
            return false;
        }
    }
    // Penalties make faces win over edges, and A's faces over B's, unless clearly worse.
    const auto score = [&](int id) {
        const float penalty = id < 3 ? 0.0F : (id < face_axes ? face_b_penalty : edge_penalty);
        return axes[static_cast<std::size_t>(id)].separation - penalty;
    };
    int best = 0;
    for (int id = 1; id < total_axes; ++id) {
        if (axes[static_cast<std::size_t>(id)].valid && score(id) > score(best)) {
            best = id;
        }
    }
    if (std::cmp_less(previous_axis, total_axes) && axes[previous_axis].valid &&
        score(previous_axis) >= score(best) - hysteresis) {
        best = previous_axis;
    }
    const Vec3 normal = axes[static_cast<std::size_t>(best)].axis;
    out.normal = normal;
    out.axis = static_cast<std::uint8_t>(best);
    if (best < 3) {
        face_contact(a, b, best, normal, margin, static_cast<std::uint32_t>(best), out);
    } else if (best < face_axes) {
        face_contact(b, a, best - 3, -normal, margin, static_cast<std::uint32_t>(best), out);
    } else {
        Vec3 a_from;
        Vec3 a_to;
        Vec3 b_from;
        Vec3 b_to;
        const std::uint32_t a_edge = support_edge(a, (best - face_axes) / 3, normal, a_from, a_to);
        const std::uint32_t b_edge = support_edge(b, (best - face_axes) % 3, -normal, b_from, b_to);
        const ClosestPair pair = closest_segment_segment(a_from, a_to, b_from, b_to);
        out.points[0] = {.position = (pair.first + pair.second) * 0.5F,
                         .separation = axes[static_cast<std::size_t>(best)].separation,
                         .feature = (static_cast<std::uint32_t>(best) << 16) | (a_edge << 4) | b_edge};
        out.count = 1;
    }
    return out.count > 0;
}

}  // namespace retreat::physics
