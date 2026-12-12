#pragma once

// The physics world. A plain value: copying it is a snapshot (static bodies are shared, never
// copied). Step order and every list order depend only on body ids, never on addresses or hashes.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "retreat_engine_physics_spike/collision.hpp"
#include "retreat_engine_physics_spike/shape.hpp"

namespace retreat::physics {

constexpr float tick_seconds = 1.0F / 64.0F;  // the engine's fixed timestep
constexpr float gravity_y = -9.81F;
constexpr int substeps = 4;

/// Moving bodies are `index`, static bodies `index | static_bit`; ids are never reused for statics.
using BodyId = std::uint32_t;
constexpr BodyId static_bit = 0x80000000U;
inline bool is_static_id(BodyId id) {
    return (id & static_bit) != 0;
}

struct BodyDesc {
    std::string name;
    BodyKind kind = BodyKind::Dynamic;
    Shape shape;
    Vec3 shape_offset{};
    Vec3 position{};  // the entity's origin
    Quat rotation{};
};

/// How a character steps and what it stands on (retreat_engine_api: CharacterStepping/Ground).
struct Stepping {
    float max_step_height = 0.3F;
    float min_ground_normal_y = 0.7F;  // cosine of the steepest walkable slope
};
struct Ground {
    bool grounded = false;
    Vec3 normal{0.0F, 1.0F, 0.0F};
};

struct MovingBody {
    std::string name;
    BodyKind kind = BodyKind::Dynamic;
    Shape shape;
    Vec3 shape_offset{};
    Vec3 center{};  // the shape's center (the center of mass)
    Quat rotation{};
    Vec3 linear{};
    Vec3 angular{};
    float inverse_mass = 0;
    Vec3 inverse_inertia{};  // local, diagonal
    float sleep_time = 0;
    bool asleep = false;
    bool alive = false;
    std::optional<Stepping> stepping;
    Ground ground;
};

struct StaticBody {
    std::string name;
    Shape shape;
    Vec3 center{};
    Vec3 shape_offset{};
    Quat rotation{};
};

struct CachedPoint {
    Vec3 position;
    float separation = 0;
    std::uint32_t feature = 0;
    float normal_impulse = 0;
    Vec3 friction_impulse{};
};

/// The contact between two bodies, kept from tick to tick for warm starting.
struct Contact {
    BodyId a = 0;  // always a moving body
    BodyId b = 0;
    Vec3 normal{};
    std::uint8_t axis = no_axis;
    int count = 0;
    CachedPoint points[max_contact_points];
};

struct StepStats {
    int pairs = 0;
    int contacts = 0;
    int awake = 0;
};

struct CastHit {
    BodyId body = 0;
    float distance = 0;  // 0 when the cast starts overlapping
    Vec3 normal{};
    Vec3 point{};
};

class World {
public:
    World();

    BodyId add(const BodyDesc& desc);
    void remove(BodyId id);  // moving bodies only
    void step();

    [[nodiscard]] const MovingBody& body(BodyId id) const {
        return bodies_[id];
    }
    [[nodiscard]] Vec3 position(BodyId id) const;  // the entity's origin
    [[nodiscard]] const std::vector<MovingBody>& moving() const {
        return bodies_;
    }
    [[nodiscard]] const std::vector<StaticBody>& statics() const {
        return *statics_;
    }
    [[nodiscard]] const std::vector<Contact>& contacts() const {
        return contacts_;
    }
    [[nodiscard]] const StepStats& stats() const {
        return stats_;
    }

    void set_velocity(BodyId id, Vec3 linear);
    void set_angular_velocity(BodyId id, Vec3 angular);
    void teleport(BodyId id, Vec3 position);
    void set_stepping(BodyId id, Stepping stepping);

    /// The first live body a ball or capsule (a ray is a ball of radius 0) hits along a unit
    /// direction; ties go to the lower id.
    [[nodiscard]] std::optional<CastHit> cast(const Shape& shape, Vec3 origin, Vec3 direction, float max_distance,
                                              BodyId exclude) const;
    /// Turns a character's requested velocity into one that follows ground and steps
    /// (character_stepping.rs). Call before step().
    void step_character(BodyId id);

    /// FNV-1a 64 over every body's name and exact pose bits, in name order (as `state.hash`).
    [[nodiscard]] std::uint64_t state_hash() const;
    /// Hash of every bit a snapshot holds: velocities, sleep state, cached impulses too.
    [[nodiscard]] std::uint64_t full_hash() const;

private:
    [[nodiscard]] Placed placed(BodyId id) const;
    void wake_neighbours(BodyId id);  // and forget the contacts of `id`
    void find_contacts();
    void wake_islands();
    void solve();
    void update_sleep();

    std::vector<MovingBody> bodies_;
    std::vector<BodyId> free_;
    std::shared_ptr<std::vector<StaticBody>> statics_;
    std::vector<Contact> contacts_;
    StepStats stats_;
};

}  // namespace retreat::physics
