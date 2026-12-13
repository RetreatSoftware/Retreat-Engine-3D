#include "retreat_engine_physics/physics_error.hpp"

namespace retreat::engine_physics {

const char* describe(PhysicsError error) {
    switch (error) {
        case PhysicsError::EmptyKey:
            return "a body needs a non-empty key (its entity name): add it with BodyDesc::key set";
        case PhysicsError::DuplicateKey:
            return "another live body already has this key: keys are unique, so give the body its own entity name "
                   "(a retired body keeps its key until it is removed)";
        case PhysicsError::InvalidShape:
            return "a shape size is not finite and positive (capsule half height: not negative): fix the "
                   "PhysicsBody description";
        case PhysicsError::NonFinite:
            return "a position, rotation or velocity is NaN or infinite: find the code that produced it, the "
                   "body was left unchanged";
        case PhysicsError::UnknownBody:
            return "the body id names no live body: it was removed, or belongs to another store";
        case PhysicsError::StaticBody:
            return "this operation needs a moving body but the id names a static one";
        case PhysicsError::RotationLocked:
            return "a character never rotates: do not set its angular velocity (turn its look instead)";
        case PhysicsError::InvalidMaterial:
            return "friction must be 0 or more and restitution 0 to 1 (anything else adds energy): fix the "
                   "body description";
        case PhysicsError::MovingBody:
            return "this operation needs a static body but the id names a moving one: remove it instead";
        case PhysicsError::NotRetired:
            return "only a retired static body can be released: call retire first";
    }
    return "unknown PhysicsError";
}

}  // namespace retreat::engine_physics
