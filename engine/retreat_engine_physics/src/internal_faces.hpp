// The tiled-floor seam fix (private to the library). Speculative contacts would otherwise catch on the side face
// of the next box of a floor: that face is covered by the neighbouring box, so no contact may point out of it.
// Chosen over merging coplanar statics: casts and map zones need each box on its own, and merged rectangles
// still leave seams between each other. Decision record: engine CLAUDE.md, "C++ physics".
#pragma once

#include <span>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_physics/body_store.hpp"
#include "retreat_engine_physics/contact.hpp"

namespace retreat::engine_physics {

// Faces count as covered across gaps and height differences up to this many metres.
inline constexpr float seam_tolerance = 0.005F;

// The internal faces of the static box `self`: each face whose whole rectangle is covered by other static boxes
// of the same zone that are parallel to it and fill the space just outside it. `neighbours` may hold any
// statics (self included, it is skipped by key). Non-cuboids have no faces.
[[nodiscard]] FaceMask internal_faces_of(const StaticBody& self, std::span<const StaticBody* const> neighbours);

// True when a normal leaving a box (in the box's local frame) leans out of one of its internal faces.
[[nodiscard]] bool leans_into_internal_face(coresdk_math::Vec3 local_outward, FaceMask internal);

}  // namespace retreat::engine_physics
