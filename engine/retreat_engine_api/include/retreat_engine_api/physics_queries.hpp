// Ray, shape and arc casts against the physics bodies where they are now (port of `physics_queries.rs` and
// `ArcCast`). The closest hit wins; equal distances go to the smaller name. The engine installs the functions in
// PhysicsCaster.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/entity.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

struct RayCast {
    coresdk_math::Vec3 origin;
    coresdk_math::Vec3 direction;  // any non-zero length
    float max_distance = 0.0F;
    std::vector<Entity> exclude{};
};

// A shape swept from `origin` (its center), keeping `rotation`.
struct ShapeCast {
    PhysicsShape shape{};
    coresdk_math::Vec3 origin;
    coresdk_math::Quat rotation{};
    coresdk_math::Vec3 direction;
    float max_distance = 0.0F;
    std::vector<Entity> exclude{};
};

// A swing: `rays` balls swept from `origin`, spread across `arc_degrees` around `forward`, turning about `up`.
struct ArcCast {
    coresdk_math::Vec3 origin;
    coresdk_math::Vec3 forward;
    coresdk_math::Vec3 up;
    float arc_degrees = 0.0F;
    float reach = 0.0F;
    float radius = 0.0F;
    std::uint32_t rays = 1;
    std::vector<Entity> exclude{};
};

struct CastHit {
    Entity entity;
    std::string name;
    float distance = 0.0F;
    coresdk_math::Vec3 point;
    coresdk_math::Vec3 normal;
};

struct PhysicsCaster {
    std::optional<CastHit> (*ray)(World&, const RayCast&) = nullptr;
    std::optional<CastHit> (*shape)(World&, const ShapeCast&) = nullptr;
    std::vector<CastHit> (*arc)(World&, const ArcCast&) = nullptr;
};

// FatalError when no engine installed a PhysicsCaster (a test may insert its own).
[[nodiscard]] std::optional<CastHit> cast_ray(World& world, const RayCast& cast);
[[nodiscard]] std::optional<CastHit> cast_shape(World& world, const ShapeCast& cast);
[[nodiscard]] std::vector<CastHit> cast_arc(World& world, const ArcCast& cast);

}  // namespace retreat::engine_api
