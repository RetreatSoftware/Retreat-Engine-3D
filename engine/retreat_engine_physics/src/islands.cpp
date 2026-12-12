#include "islands.hpp"

#include "retreat_engine_physics/tick.hpp"

namespace retreat::engine_physics {
namespace {

[[nodiscard]] std::uint32_t find_root(std::vector<std::uint32_t>& parent, std::uint32_t slot) {
    while (parent[slot] != slot) {
        parent[slot] = parent[parent[slot]];
        slot = parent[slot];
    }
    return slot;
}

[[nodiscard]] bool is_still(const MovingBody& body) {
    return body.kind == BodyKind::Dynamic && length_squared(body.linear) < sleep_linear_speed * sleep_linear_speed &&
           length_squared(body.angular) < sleep_angular_speed * sleep_angular_speed;
}

[[nodiscard]] Motion motion_of(const MovingBody& body) {
    return {.position = body.position,
            .rotation = body.rotation,
            .linear = body.linear,
            .angular = body.angular,
            .sleep_time = body.sleep_time,
            .asleep = body.asleep};
}

// A live body with finite values: writing its own motion back cannot fail.
void write(BodyStore& store, std::uint32_t slot, const Motion& motion) {
    [[maybe_unused]] const auto written = store.write_motion(store.moving_id(slot), motion);
}

}  // namespace

std::vector<std::uint32_t> island_roots(const BodyStore& store, std::span<const Contact> contacts) {
    const auto count = static_cast<std::uint32_t>(store.moving_slots().size());
    std::vector<std::uint32_t> parent(count);
    for (std::uint32_t slot = 0; slot < count; ++slot) {
        parent[slot] = slot;
    }
    for (const Contact& contact : contacts) {
        if (contact.second.is_static()) {
            continue;
        }
        const std::uint32_t a = find_root(parent, contact.first.index());
        const std::uint32_t b = find_root(parent, contact.second.index());
        if (a == b) {
            continue;
        }
        const bool a_is_lower = store.rank_of(store.moving_id(a)) < store.rank_of(store.moving_id(b));
        parent[a_is_lower ? b : a] = a_is_lower ? a : b;
    }
    for (std::uint32_t slot = 0; slot < count; ++slot) {
        parent[slot] = find_root(parent, slot);
    }
    return parent;
}

void wake_islands(BodyStore& store, std::span<const std::uint32_t> roots) {
    const auto bodies = store.moving_slots();
    std::vector<bool> awake(bodies.size(), false);
    for (std::uint32_t slot = 0; slot < bodies.size(); ++slot) {
        if (bodies[slot].alive && !bodies[slot].asleep) {
            awake[roots[slot]] = true;
        }
    }
    for (std::uint32_t slot = 0; slot < bodies.size(); ++slot) {
        if (bodies[slot].alive && bodies[slot].asleep && awake[roots[slot]]) {
            store.wake(store.moving_id(slot));
        }
    }
}

std::uint32_t update_sleep(BodyStore& store, std::span<const std::uint32_t> roots) {
    const auto bodies = store.moving_slots();
    std::vector<bool> may_sleep(bodies.size(), true);
    for (std::uint32_t slot = 0; slot < bodies.size(); ++slot) {
        const MovingBody& body = bodies[slot];
        if (!body.alive || body.asleep) {
            continue;
        }
        Motion motion = motion_of(body);
        motion.sleep_time = is_still(body) ? body.sleep_time + tick_seconds : 0.0F;
        if (motion.sleep_time < sleep_after_seconds) {
            may_sleep[roots[slot]] = false;
        }
        write(store, slot, motion);
    }
    std::uint32_t awake = 0;
    for (std::uint32_t slot = 0; slot < bodies.size(); ++slot) {
        const MovingBody& body = bodies[slot];
        if (!body.alive || body.asleep) {
            continue;
        }
        if (!may_sleep[roots[slot]]) {
            ++awake;
            continue;
        }
        Motion motion = motion_of(body);
        motion.asleep = true;
        motion.linear = {};
        motion.angular = {};
        write(store, slot, motion);
    }
    return awake;
}

}  // namespace retreat::engine_physics
