// Broad-phase cost with 1000 moving bodies and 1500 static boxes (the mines' size), the persistent grid against a
// sweep that includes every static body each call (what the spike did). Run by hand on a release preset.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <print>
#include <vector>

#include "retreat_engine_physics/broad_phase.hpp"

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
            entries.push_back({.box = grown(bounds_of(body.shape, body.center, body.rotation), settings.contact_margin),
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
