// Run by hand on a release preset: the broad phase with 1000 moving bodies and 1500 static boxes (the mines'
// size), the persistent grid against a sweep over every body (what the spike did), then the world step and a
// snapshot copy on the spike's box rain, then casts per millisecond on the 1000 moving + 1500 static scene.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <print>
#include <vector>

#include "../tests/world_scenes.hpp"
#include "retreat_engine_physics/broad_phase.hpp"
#include "retreat_engine_physics/query.hpp"
#include "retreat_engine_physics/world.hpp"

namespace {

using namespace retreat::engine_physics;
using retreat::coresdk_math::Vec3;

// The spike's way: one sort and sweep over every moving and static body (no key order, only counting pairs).
std::size_t sweep_everything(const BodyStore& store, const BroadPhaseSettings& settings) {
    struct Entry {
        Aabb box;
        bool awake = false;
    };
    std::vector<Entry> entries;
    for (const MovingBody& body : store.moving_slots()) {
        if (body.alive) {
            entries.push_back(
                {.box = grown(bounds_of(body.shape, body.center(), body.rotation), settings.contact_margin),
                 .awake = !body.asleep});
        }
    }
    for (std::uint32_t i = 0; i < store.static_count(); ++i) {
        const StaticBody& body = store.static_body(BodyId::fixed(i));
        entries.push_back({.box = bounds_of(body.shape, body.center, body.rotation), .awake = false});
    }
    std::ranges::sort(entries, [](const Entry& l, const Entry& r) { return l.box.low.x < r.box.low.x; });
    std::size_t count = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        for (std::size_t j = i + 1; j < entries.size() && entries[j].box.low.x <= entries[i].box.high.x; ++j) {
            if ((entries[i].awake || entries[j].awake) && overlaps(entries[i].box, entries[j].box)) {
                ++count;
            }
        }
    }
    return count;
}

template <typename Function>
double median_ms(Function&& function) {
    std::vector<double> times;
    for (int i = 0; i < 101; ++i) {
        const auto start = std::chrono::steady_clock::now();
        function();
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::ranges::sort(times);
    return times[times.size() / 2];
}

template <typename Function>
double timed_ms(Function&& function) {
    const auto start = std::chrono::steady_clock::now();
    function();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// Falling: the mean step of the first 256 ticks while the pile forms. At rest: the median step after 20 s.
// Snapshot: 100 copies kept alive.
bool bench_world(int count) {
    World world;
    for (const BodyDesc& body : retreat::engine_physics::test::box_rain(count, false)) {
        if (!world.add(body).has_value()) {
            return false;
        }
    }
    bool stepped = true;
    const auto step = [&] { stepped = stepped && world.step().has_value(); };
    constexpr int falling_ticks = 256;
    double falling_ms = 0.0;
    for (int i = 0; i < falling_ticks; ++i) {
        falling_ms += timed_ms(step);
    }
    for (int i = falling_ticks; i < 1280; ++i) {
        step();
    }
    const double rest_ms = median_ms(step);
    std::vector<World> copies;
    copies.reserve(100);
    const double copies_ms = timed_ms([&] {
        for (int i = 0; i < 100; ++i) {
            copies.push_back(world);
        }
    });
    std::println("{} boxes: falling mean {:.3f} ms, at rest median {:.3f} ms, snapshot copy {:.1f} us", count,
                 falling_ms / falling_ticks, rest_ms, copies_ms * 10.0);
    return stepped;
}

constexpr int casts = 1000;

// Casts per millisecond: `casts` casts of one kind from points spread over the map, 20 m long, level.
void bench_queries(const BodyStore& store) {
    std::uint32_t random = 999;
    const auto next = [&random] {
        random = (random * 1664525U) + 1013904223U;
        return static_cast<float>(random >> 8) / 16777216.0F;
    };
    std::vector<RayCast> rays;
    rays.reserve(casts);
    for (int i = 0; i < casts; ++i) {
        rays.push_back({.origin = {(next() * 150.0F) - 75.0F, 1.0F, (next() * 150.0F) - 75.0F},
                        .direction = {next() - 0.5F, 0.0F, next() - 0.5F},
                        .max_distance = 20.0F});
    }
    const auto report = [](const char* name, auto&& cast_one) {
        std::size_t hits = 0;
        const double ms = median_ms([&] {
            hits = 0;
            for (int i = 0; i < casts; ++i) {
                hits += cast_one(i);
            }
        });
        std::println("  {}: {:.0f} casts per ms ({} hits of {})", name, casts / ms, hits, casts);
    };
    std::println("casts, 20 m, 1000 moving + 1500 static bodies");
    const auto shape_cast = [&](const Shape& shape) {
        return [&store, &rays, shape](int i) -> std::size_t {
            return cast_shape(store, {.shape = shape,
                                      .origin = rays[i].origin,
                                      .rotation = {},
                                      .direction = rays[i].direction,
                                      .max_distance = rays[i].max_distance})
                           .has_value()
                       ? 1U
                       : 0U;
        };
    };
    report("ray", [&](int i) -> std::size_t { return cast_ray(store, rays[i]).has_value() ? 1U : 0U; });
    report("ball 0.3", shape_cast(Shape::ball(0.3F)));
    report("capsule 0.5 0.4", shape_cast(Shape::capsule(0.5F, 0.4F)));
    report("box 0.3", shape_cast(Shape::cuboid({0.3F, 0.3F, 0.3F})));
    report("arc 120 deg, 9 rays, 2 m", [&](int i) -> std::size_t {
        return cast_arc(store, {.origin = rays[i].origin,
                                .forward = rays[i].direction,
                                .up = {0.0F, 1.0F, 0.0F},
                                .arc_degrees = 120.0F,
                                .reach = 2.0F,
                                .radius = 0.3F,
                                .rays = 9})
            .size();
    });
}

int run() {
    BodyStore store;
    std::uint32_t random = 12345;
    const auto next = [&random] {
        random = (random * 1664525U) + 1013904223U;
        return static_cast<float>(random >> 8) / 16777216.0F;
    };
    // 1500 statics: wall pieces on a 150 m x 150 m map, like a mines level.
    for (int i = 0; i < 1500; ++i) {
        const auto wall = store.add({.key = BodyKey("wall_" + std::to_string(i)),
                                     .kind = BodyKind::Fixed,
                                     .shape = Shape::cuboid({0.5F + next(), 2.0F, 0.5F + next()}),
                                     .shape_offset = {},
                                     .position = {(next() * 150.0F) - 75.0F, 1.0F, (next() * 150.0F) - 75.0F},
                                     .rotation = {}});
        if (!wall.has_value()) {
            return 1;
        }
    }
    // 1000 movers, a quarter of them asleep.
    for (int i = 0; i < 1000; ++i) {
        const auto id = store.add({.key = BodyKey("body_" + std::to_string(i)),
                                   .kind = BodyKind::Dynamic,
                                   .shape = Shape::cuboid({0.25F, 0.25F, 0.25F}),
                                   .shape_offset = {},
                                   .position = {(next() * 150.0F) - 75.0F, 0.5F + next(), (next() * 150.0F) - 75.0F},
                                   .rotation = {}});
        if (!id.has_value() || (i % 4 == 0 && !store.set_asleep(*id, true).has_value())) {
            return 1;
        }
    }
    const BroadPhaseSettings settings;
    std::size_t pairs = 0;
    std::size_t spike_pairs = 0;
    const double grid_ms = median_ms([&] { pairs = find_pairs(store, settings).size(); });
    const double spike_ms = median_ms([&] { spike_pairs = sweep_everything(store, settings); });
    std::println("1000 moving + 1500 static bodies");
    std::println("  find_pairs (sweep + static grid, key order): median {:.3f} ms, {} pairs", grid_ms, pairs);
    std::println("  spike-style sweep over every body (no key order): median {:.3f} ms, {} pairs", spike_ms,
                 spike_pairs);
    bench_queries(store);
    if (!bench_world(200) || !bench_world(1000)) {
        return 1;
    }
    return 0;
}

}  // namespace

int main() {
    try {
        return run();
    } catch (...) {
        return 1;
    }
}
