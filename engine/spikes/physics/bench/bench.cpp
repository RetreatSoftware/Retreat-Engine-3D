// Step cost of the box rain with 200 and 1000 bodies: while falling and piling, and at rest.

#include <algorithm>
#include <chrono>
#include <print>
#include <vector>

#include "retreat_engine_physics_spike/scenes.hpp"

namespace {

using namespace retreat::physics;

void run(int count) {
    World world = box_rain_scene(count, false);
    const auto measure = [&world](const char* label, int ticks) {
        std::vector<double> times;
        double total = 0;
        int contacts = 0;
        for (int i = 0; i < ticks; ++i) {
            const auto start = std::chrono::steady_clock::now();
            world.step();
            const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
            total += took.count();
            times.push_back(took.count());
            contacts += world.stats().contacts;
        }
        std::ranges::sort(times);
        std::println("  {:<8} avg {:.3f} ms  median {:.3f} ms  p95 {:.3f} ms  contacts {}  awake {}", label,
                     total / ticks, times[times.size() / 2], times[(times.size() * 95) / 100], contacts / ticks,
                     world.stats().awake);
    };
    std::println("{} bodies", count);
    measure("falling", 256);
    measure("settling", 744);
    measure("resting", 256);
    std::vector<World> snapshots;
    snapshots.reserve(100);
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) {
        snapshots.push_back(world);
    }
    const std::chrono::duration<double, std::micro> took = std::chrono::steady_clock::now() - start;
    std::println("  snapshot copy {:.1f} us", took.count() / 100.0);
}

}  // namespace

int main() {
    try {
        run(200);
        run(1000);
    } catch (...) {
        return 1;
    }
    return 0;
}
