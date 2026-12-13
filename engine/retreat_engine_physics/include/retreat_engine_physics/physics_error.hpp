// Failures the caller of the physics library can cause or recover from.
#pragma once

#include <cstdint>

namespace retreat::engine_physics {

enum class PhysicsError : std::uint8_t {
    EmptyKey,         // a body was added with an empty key
    DuplicateKey,     // another live body (moving or static) already has this key
    InvalidShape,     // a shape size is not finite or not positive
    NonFinite,        // a position, rotation or velocity is NaN or infinite
    UnknownBody,      // the id names no live body
    StaticBody,       // the operation needs a moving body
    RotationLocked,   // a character's rotation is locked
    InvalidMaterial,  // friction is negative, or restitution is outside 0 to 1
    MovingBody,       // the operation needs a static body
    NotRetired,       // only a retired static body can be released
};

// What went wrong and what to do.
[[nodiscard]] const char* describe(PhysicsError error);

}  // namespace retreat::engine_physics
