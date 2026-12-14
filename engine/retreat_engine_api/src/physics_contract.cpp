#include "retreat_engine_api/physics_contract.hpp"

#include <cmath>
#include <string>

#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_api/lag_compensation.hpp"
#include "retreat_engine_api/map_zones.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/physics_queries.hpp"

namespace retreat::engine_api {
namespace {

using coresdk_math::Vec3;

[[nodiscard]] bool positive(float value) {
    return std::isfinite(value) && value > 0.0F;
}

struct PhysicsContractDeclared {};

}  // namespace

void add_physics_contract(App& app) {
    add_input_contract(app);
    if (app.world().try_resource<PhysicsContractDeclared>() != nullptr) {
        return;
    }
    app.insert_resource(PhysicsContractDeclared{});
    app.declare_set(Schedule::FixedUpdate, set_desc(std::string(map_zone_set), {std::string(input_actions_set)}));
    app.declare_set(Schedule::FixedUpdate, set_desc(std::string(physics_control_set), {std::string(map_zone_set)}));
}

PhysicsShape PhysicsShape::cuboid(Vec3 half) {
    PhysicsShape shape;
    shape.half_extents = half;
    return shape;
}

PhysicsShape PhysicsShape::ball(float radius) {
    PhysicsShape shape;
    shape.type = PhysicsShapeType::Ball;
    shape.radius = radius;
    return shape;
}

PhysicsShape PhysicsShape::capsule(float half_height, float radius) {
    PhysicsShape shape;
    shape.type = PhysicsShapeType::Capsule;
    shape.half_height = half_height;
    shape.radius = radius;
    return shape;
}

bool PhysicsShape::is_valid() const {
    switch (type) {
        case PhysicsShapeType::Cuboid:
            return positive(half_extents.x) && positive(half_extents.y) && positive(half_extents.z);
        case PhysicsShapeType::Ball:
            return positive(radius);
        case PhysicsShapeType::Capsule:
            return positive(half_height) && positive(radius);
    }
    return false;
}

PhysicsBody PhysicsBody::character(float half_height, float radius) {
    PhysicsBody body;
    body.kind = PhysicsBodyKind::Character;
    body.shape = PhysicsShape::capsule(half_height, radius);
    return body;
}

PhysicsBody PhysicsBody::dynamic_cube(float size) {
    PhysicsBody body;
    body.shape = PhysicsShape::cuboid({size / 2.0F, size / 2.0F, size / 2.0F});
    return body;
}

namespace {

[[nodiscard]] const PhysicsCaster& caster(World& world) {
    const PhysicsCaster* found = world.try_resource<PhysicsCaster>();
    if (found == nullptr) {
        throw FatalError("no PhysicsCaster: install the engine's physics (or insert a PhysicsCaster in a test)");
    }
    return *found;
}

}  // namespace

std::optional<CastHit> cast_ray(World& world, const RayCast& cast) {
    return caster(world).ray(world, cast);
}

std::optional<CastHit> cast_shape(World& world, const ShapeCast& cast) {
    return caster(world).shape(world, cast);
}

std::vector<CastHit> cast_arc(World& world, const ArcCast& cast) {
    return caster(world).arc(world, cast);
}

namespace {

[[nodiscard]] const LagCaster& lag_caster_of(World& world) {
    const LagCaster* found = world.try_resource<LagCaster>();
    if (found == nullptr) {
        throw FatalError("no LagCaster: install the engine's physics (or insert a LagCaster in a test)");
    }
    return *found;
}

}  // namespace

std::optional<CastHit> cast_ray_at(World& world, const RayCast& cast, double view_tick) {
    return lag_caster_of(world).ray(world, cast, view_tick);
}

std::optional<CastHit> cast_shape_at(World& world, const ShapeCast& cast, double view_tick) {
    return lag_caster_of(world).shape(world, cast, view_tick);
}

std::vector<CastHit> cast_arc_at(World& world, const ArcCast& cast, double view_tick) {
    return lag_caster_of(world).arc(world, cast, view_tick);
}

}  // namespace retreat::engine_api
