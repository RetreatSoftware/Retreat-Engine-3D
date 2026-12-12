// The library's broad phase, narrow phase and contact cache on the spike's box rain: the spike steps the world,
// the library sees the same poses and velocities each tick, and the contact counts and times are compared.
// Run by hand on a release preset.

#include <chrono>
#include <cstddef>
#include <print>
#include <string>

#include "retreat_engine_physics/broad_phase.hpp"
#include "retreat_engine_physics/contact_cache.hpp"
#include "retreat_engine_physics_spike/scenes.hpp"

namespace {

namespace spike = retreat::physics;
using namespace retreat::engine_physics;
using retreat::coresdk_math::Quat;
using retreat::coresdk_math::Vec3;

[[nodiscard]] Vec3 vec(const spike::Vec3& v) {
    return {v.x, v.y, v.z};
}

[[nodiscard]] Quat quat(const spike::Quat& q) {
    return {q.x, q.y, q.z, q.w};
}

[[nodiscard]] Shape shape_of(const spike::Shape& shape) {
    switch (shape.type) {
        case spike::ShapeType::Ball:
            return Shape::ball(shape.radius);
        case spike::ShapeType::Capsule:
            return Shape::capsule(shape.half_height, shape.radius);
        case spike::ShapeType::Cuboid:
            break;
    }
    return Shape::cuboid(vec(shape.half));
}

// The same bodies in the same order, so every body keeps its id from tick to tick.
[[nodiscard]] bool mirror(const spike::World& world, BodyStore& store) {
    store = BodyStore();
    for (const spike::StaticBody& body : world.statics()) {
        if (!store
                 .add({.key = BodyKey(body.name),
                       .kind = BodyKind::Fixed,
                       .shape = shape_of(body.shape),
                       .shape_offset = {},
                       .position = vec(body.center),
                       .rotation = quat(body.rotation)})
                 .has_value()) {
            return false;
        }
    }
    for (const spike::MovingBody& body : world.moving()) {
        const auto id = store.add({.key = BodyKey(body.name),
                                   .kind = BodyKind::Dynamic,
                                   .shape = shape_of(body.shape),
                                   .shape_offset = {},
                                   .position = vec(body.center),
                                   .rotation = quat(body.rotation)});
        if (!id.has_value() || !store.set_linear_velocity(*id, vec(body.linear)).has_value() ||
            !store.set_asleep(*id, body.asleep).has_value()) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] double milliseconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

[[nodiscard]] int run(int count) {
    spike::World world = spike::box_rain_scene(count, false);
    BodyStore store;
    ContactCache cache;
    const BroadPhaseSettings settings;
    constexpr int ticks = 256;
    std::size_t spike_contacts = 0;
    std::size_t contacts = 0;
    std::size_t points = 0;
    double pairs_ms = 0.0;
    double narrow_ms = 0.0;
    for (int tick = 0; tick < ticks; ++tick) {
        if (!mirror(world, store)) {
            return 1;
        }
        auto start = std::chrono::steady_clock::now();
        const auto pairs = find_pairs(store, settings);
        pairs_ms += milliseconds_since(start);
        start = std::chrono::steady_clock::now();
        cache.update(store, pairs, settings);
        narrow_ms += milliseconds_since(start);
        world.step();
        spike_contacts += world.contacts().size();
        contacts += cache.contacts().size();
        for (const Contact& contact : cache.contacts()) {
            points += static_cast<std::size_t>(contact.count);
        }
    }
    std::println(
        "{} boxes, mean of {} ticks: contacts {} (spike {}), points {}, find_pairs {:.3f} ms, "
        "narrow phase and cache {:.3f} ms",
        count, ticks, contacts / ticks, spike_contacts / ticks, points / ticks, pairs_ms / ticks, narrow_ms / ticks);
    return 0;
}

}  // namespace

int main() {
    try {
        return run(200) + run(1000);
    } catch (...) {
        return 1;
    }
}
