// State hashes: FNV-1a 64, written out so it never changes (as state_hash.rs).

#include <algorithm>
#include <bit>

#include "retreat_engine_physics_spike/world.hpp"

namespace retreat::physics {
namespace {

class Fnv1a {
public:
    void byte(std::uint8_t value) {
        hash_ = (hash_ ^ value) * 0x00000100000001b3ULL;
    }
    void text(const std::string& value) {
        for (const char c : value) {
            byte(static_cast<std::uint8_t>(c));
        }
        byte(0);
    }
    void word(std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            byte(static_cast<std::uint8_t>(value >> shift));
        }
    }
    void real(float value) {
        word(std::bit_cast<std::uint32_t>(value));
    }
    void vec(Vec3 v) {
        real(v.x);
        real(v.y);
        real(v.z);
    }
    void quat(Quat q) {
        real(q.x);
        real(q.y);
        real(q.z);
        real(q.w);
    }
    [[nodiscard]] std::uint64_t value() const {
        return hash_;
    }

private:
    std::uint64_t hash_ = 0xcbf29ce484222325ULL;
};

}  // namespace

std::uint64_t World::state_hash() const {
    struct Pose {
        const std::string* name;
        Vec3 position;
        Quat rotation;
        BodyId id;
    };
    std::vector<Pose> poses;
    for (BodyId id = 0; id < bodies_.size(); ++id) {
        if (bodies_[id].alive) {
            poses.push_back(
                {.name = &bodies_[id].name, .position = position(id), .rotation = bodies_[id].rotation, .id = id});
        }
    }
    for (std::size_t i = 0; i < statics_->size(); ++i) {
        const StaticBody& body = (*statics_)[i];
        poses.push_back({.name = &body.name,
                         .position = body.center - rotate(body.rotation, body.shape_offset),
                         .rotation = body.rotation,
                         .id = static_bit | static_cast<BodyId>(i)});
    }
    // Names should be unique; the id breaks a tie so both standard libraries agree.
    std::ranges::sort(
        poses, [](const Pose& l, const Pose& r) { return *l.name != *r.name ? *l.name < *r.name : l.id < r.id; });
    Fnv1a hash;
    for (const Pose& pose : poses) {
        hash.text(*pose.name);
        hash.vec(pose.position);
        hash.quat(pose.rotation);
    }
    return hash.value();
}

std::uint64_t World::full_hash() const {
    Fnv1a hash;
    for (const MovingBody& body : bodies_) {
        hash.byte(body.alive ? 1 : 0);
        hash.text(body.name);
        hash.vec(body.center);
        hash.quat(body.rotation);
        hash.vec(body.linear);
        hash.vec(body.angular);
        hash.real(body.sleep_time);
        hash.byte(body.asleep ? 1 : 0);
        hash.byte(body.ground.grounded ? 1 : 0);
        hash.vec(body.ground.normal);
    }
    for (const Contact& contact : contacts_) {
        hash.word(contact.a);
        hash.word(contact.b);
        hash.byte(contact.axis);
        hash.vec(contact.normal);
        for (int i = 0; i < contact.count; ++i) {
            const CachedPoint& point = contact.points[i];
            hash.vec(point.position);
            hash.real(point.separation);
            hash.word(point.feature);
            hash.real(point.normal_impulse);
            hash.vec(point.friction_impulse);
        }
    }
    for (const BodyId id : free_) {
        hash.word(id);
    }
    return hash.value();
}

}  // namespace retreat::physics
