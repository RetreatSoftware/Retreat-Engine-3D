// How game code and modules ask for a physics body, without naming the physics library (port of
// `physics_body.rs`).
//
// An entity with a PhysicsBody, a unique name and no parent becomes a rigid body: at the next fixed tick the engine
// adds it to the physics world, keyed by its name, and copies its pose back to the entity's Transform every tick.
// The description is read once; later edits are ignored. Do not despawn a body in a networked game: add
// RemovePhysicsBody (retired.hpp).
#pragma once

#include <cstdint>
#include <string_view>

#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_api {

// The FixedUpdate set for systems that drive bodies (character controllers): after the tick's commands and input,
// before stepping, velocity requests and the physics step, so the server, a client and a replay act alike.
// Declared by the engine's physics; add_physics_contract declares it for tests.
inline constexpr std::string_view physics_control_set = "physics.control";

enum class PhysicsBodyKind : std::uint8_t {
    Dynamic,  // moved by gravity and collisions
    // An upright character: moved by collisions and by the velocity the game sets. Rotation locked, **no engine
    // gravity** (the controller adds its own), no friction, never sleeps, continuous collision detection.
    Character,
    Fixed,  // never moves; others collide with it
};

enum class PhysicsShapeType : std::uint8_t { Cuboid, Ball, Capsule };

// The collision shape, in the entity's local units. Cuboid: `half_extents` from the center to each face. Ball:
// `radius`. Capsule: upright (Y), a cylinder of height 2 * `half_height` with a half sphere of `radius` on each end.
struct PhysicsShape {
    PhysicsShapeType type = PhysicsShapeType::Cuboid;
    coresdk_math::Vec3 half_extents{0.5F, 0.5F, 0.5F};
    float radius = 0.0F;
    float half_height = 0.0F;

    [[nodiscard]] static PhysicsShape cuboid(coresdk_math::Vec3 half);
    [[nodiscard]] static PhysicsShape ball(float radius);
    [[nodiscard]] static PhysicsShape capsule(float half_height, float radius);
    // Every size used by the type is finite and positive.
    [[nodiscard]] bool is_valid() const;
};

struct PhysicsBody {
    PhysicsBodyKind kind = PhysicsBodyKind::Dynamic;
    PhysicsShape shape{};
    // Where the shape's center sits relative to the entity's origin (a ground slab whose top face is the origin
    // has offset (0, -half_height, 0)).
    coresdk_math::Vec3 shape_offset{};

    // An upright character capsule centered on the entity.
    [[nodiscard]] static PhysicsBody character(float half_height, float radius);
    // A dynamic box with edge length `size`, centered on the entity.
    [[nodiscard]] static PhysicsBody dynamic_cube(float size);
};

// A body's velocity (units and radians per second), written by the engine after each step, rewind and teleport.
// Read only for game code: use PhysicsVelocitySet or PhysicsVelocityChange.
struct PhysicsVelocity {
    coresdk_math::Vec3 linear;
    coresdk_math::Vec3 angular;
};

// Requests, applied before the tick's physics step in the order teleport, set, change, then removed. A request
// waits until the body exists; one on a fixed body is dropped with a warning.
struct PhysicsVelocitySet {
    coresdk_math::Vec3 value;
};
struct PhysicsVelocityChange {
    coresdk_math::Vec3 value;
};
// Puts a body's origin at a position, at rest (respawn).
struct PhysicsTeleport {
    coresdk_math::Vec3 position;
};

}  // namespace retreat::engine_api
