#include "internal_faces.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"

namespace retreat::engine_physics {
namespace {

using coresdk_math::abs_of;
using coresdk_math::Axes;
using coresdk_math::axes_of;
using coresdk_math::clamp;
using coresdk_math::inverse_rotate;
using coresdk_math::Vec3;

// How far |cos| of two axes may be from 0 or 1 for the boxes to count as parallel.
constexpr float parallel_tolerance = 1e-5F;
// Normal components below this do not count as leaning.
constexpr float lean_tolerance = 1e-3F;

// An axis-aligned box in another box's local frame.
struct Local {
    Vec3 center;
    Vec3 half;
};

// `other` in the frame of `self`; false when their axes are not parallel.
[[nodiscard]] bool to_local(const StaticBody& self, const StaticBody& other, Local& out) {
    const Axes mine = axes_of(self.rotation);
    const Axes theirs = axes_of(other.rotation);
    std::array<float, 3> half{};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const float along = abs_of(dot(mine[i], theirs[j]));
            if (along > parallel_tolerance && along < 1.0F - parallel_tolerance) {
                return false;
            }
            half[static_cast<std::size_t>(i)] += along * other.shape.half[j];
        }
    }
    out.center = inverse_rotate(self.rotation, other.center - self.center);
    out.half = {half[0], half[1], half[2]};
    return true;
}

struct Rect {
    float u_low = 0.0F;
    float u_high = 0.0F;
    float v_low = 0.0F;
    float v_high = 0.0F;
};

// Is the whole of `face` inside the union of `covers`? Cuts the face at every edge of a cover and tests the
// middle of each piece, so it needs only comparisons.
[[nodiscard]] bool covered(const Rect& face, const std::vector<Rect>& covers) {
    std::vector<float> us{face.u_low, face.u_high};
    std::vector<float> vs{face.v_low, face.v_high};
    for (const Rect& cover : covers) {
        us.push_back(clamp(cover.u_low, face.u_low, face.u_high));
        us.push_back(clamp(cover.u_high, face.u_low, face.u_high));
        vs.push_back(clamp(cover.v_low, face.v_low, face.v_high));
        vs.push_back(clamp(cover.v_high, face.v_low, face.v_high));
    }
    std::ranges::sort(us);
    std::ranges::sort(vs);
    for (std::size_t i = 0; i + 1 < us.size(); ++i) {
        for (std::size_t j = 0; j + 1 < vs.size(); ++j) {
            const float u = (us[i] + us[i + 1]) * 0.5F;
            const float v = (vs[j] + vs[j + 1]) * 0.5F;
            const bool inside = std::ranges::any_of(covers, [u, v](const Rect& c) {
                return c.u_low <= u && u <= c.u_high && c.v_low <= v && v <= c.v_high;
            });
            if (!inside) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

FaceMask internal_faces_of(const StaticBody& self, std::span<const StaticBody* const> neighbours) {
    if (self.shape.type != ShapeType::Cuboid) {
        return 0;
    }
    std::vector<Local> boxes;
    for (const StaticBody* other : neighbours) {
        Local local;
        if (other->key != self.key && other->shape.type == ShapeType::Cuboid && other->zone == self.zone &&
            to_local(self, *other, local)) {
            boxes.push_back(local);
        }
    }
    FaceMask mask = 0;
    std::vector<Rect> covers;
    for (int axis = 0; axis < 3; ++axis) {
        const int u = (axis + 1) % 3;
        const int v = (axis + 2) % 3;
        const Rect face{.u_low = -self.shape.half[u],
                        .u_high = self.shape.half[u],
                        .v_low = -self.shape.half[v],
                        .v_high = self.shape.half[v]};
        const float plane = self.shape.half[axis];
        for (const bool negative : {false, true}) {
            const float side = negative ? -1.0F : 1.0F;
            covers.clear();
            for (const Local& box : boxes) {
                // Distances along the face's outward direction.
                const float middle = box.center[axis] * side;
                if (middle - box.half[axis] <= plane + seam_tolerance &&
                    middle + box.half[axis] >= plane + seam_tolerance) {
                    covers.push_back({.u_low = box.center[u] - box.half[u] - seam_tolerance,
                                      .u_high = box.center[u] + box.half[u] + seam_tolerance,
                                      .v_low = box.center[v] - box.half[v] - seam_tolerance,
                                      .v_high = box.center[v] + box.half[v] + seam_tolerance});
                }
            }
            if (!covers.empty() && covered(face, covers)) {
                mask = static_cast<FaceMask>(mask | face_bit(axis, negative));
            }
        }
    }
    return mask;
}

bool leans_into_internal_face(Vec3 local_outward, FaceMask internal) {
    for (int axis = 0; axis < 3; ++axis) {
        const float part = local_outward[axis];
        if (abs_of(part) > lean_tolerance && (internal & face_bit(axis, part < 0.0F)) != 0) {
            return true;
        }
    }
    return false;
}

}  // namespace retreat::engine_physics
