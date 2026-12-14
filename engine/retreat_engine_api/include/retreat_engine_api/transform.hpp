// Where an entity is. `Transform` is local to the parent (World::set_parent), or the world for a root: this is what
// commands and modules write. `GlobalTransform` is derived from it once per frame by `propagate_transforms` (set
// `transform_propagate_set` in PostUpdate): read it for drawing, never write it. It is an affine map, not a
// translation-rotation-scale, because a non-uniform scale under a rotation shears.
#pragma once

#include <string_view>

#include "retreat_coresdk_math/mat3.hpp"
#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

struct Transform {
    coresdk_math::Vec3 translation{};
    coresdk_math::Quat rotation{};
    coresdk_math::Vec3 scale{1.0F, 1.0F, 1.0F};
};

/// Point p maps to `linear * p + translation`.
struct GlobalTransform {
    coresdk_math::Mat3 linear{{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    coresdk_math::Vec3 translation{};
};

[[nodiscard]] GlobalTransform global_from(const Transform& local);
/// `parent` applied after `local`.
[[nodiscard]] GlobalTransform compose(const GlobalTransform& parent, const Transform& local);
[[nodiscard]] coresdk_math::Vec3 apply(const GlobalTransform& transform, coresdk_math::Vec3 point);

/// The rotation turning -Z to `direction` with +Y as close to `up` as possible. Identity when `direction` is zero; a
/// direction along `up` still points -Z at it, with an arbitrary roll.
[[nodiscard]] coresdk_math::Quat look_rotation(coresdk_math::Vec3 direction, coresdk_math::Vec3 up);

/// Writes the GlobalTransform of every entity with a Transform. A child of an entity without a Transform counts as
/// a root.
void propagate_transforms(World& world);

inline constexpr std::string_view transform_propagate_set = "transform.propagate";

}  // namespace retreat::engine_api
