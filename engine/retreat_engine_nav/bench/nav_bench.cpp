// Benchmark of the navigation grid at the size of the Dungeon-Crawler mines: about 1500 fixed boxes on a
// 250 x 250 m area with 0.5 m cells (250 000 cells, near the 262 144 limit). Not run by CTest.
// Run: engine/build/native-release/retreat_engine_nav/retreat_engine_nav_bench
#include <chrono>
#include <cstdint>
#include <print>
#include <vector>

#include "retreat_engine_nav/nav_grid.hpp"

namespace {

using retreat::engine_nav::NavBox;
using retreat::engine_nav::NavGrid;
using retreat::engine_nav::NavGridSettings;
using retreat::engine_nav::Vec2;
using retreat::engine_nav::Vec3;

// A small fixed generator: the benchmark needs the same boxes every run, not good random numbers.
std::uint32_t next_random(std::uint32_t& state) {
    state = state * 1664525U + 1013904223U;
    return state >> 8;
}

float unit(std::uint32_t& state) {
    return static_cast<float>(next_random(state) % 10000U) / 10000.0F;
}

double milliseconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

int run() {
    NavGridSettings settings;
    settings.min = Vec2(-125.0F, -125.0F);
    settings.max = Vec2(125.0F, 125.0F);
    settings.cell = 0.5F;
    settings.floor_y = 0.0F;
    settings.agent_radius = 0.4F;
    settings.agent_height = 1.8F;
    settings.step_height = 0.3F;
    std::uint32_t state = 7;
    std::vector<NavBox> boxes;
    for (int index = 0; index < 1500; ++index) {
        const Vec3 min(unit(state) * 240.0F - 120.0F, 0.0F, unit(state) * 240.0F - 120.0F);
        const bool wall = index % 2 == 0;
        const Vec3 max(min.x + (wall ? 1.0F + unit(state) * 14.0F : 1.0F), 3.0F,
                       min.z + (wall ? 1.0F : 1.0F + unit(state) * 14.0F));
        boxes.emplace_back(min, max);
    }
    const auto build_start = std::chrono::steady_clock::now();
    const auto grid = NavGrid::from_boxes(settings, boxes);
    const double build_ms = milliseconds_since(build_start);
    if (!grid) {
        std::println("invalid settings: {}", grid.error().message);
        return 1;
    }
    std::println("grid {} x {} cells, {} boxes, built in {} ms", grid->columns(), grid->rows(), boxes.size(), build_ms);
    int found = 0;
    int none = 0;
    double longest_ms = 0.0;
    const auto paths_start = std::chrono::steady_clock::now();
    constexpr int queries = 100;
    for (int query = 0; query < queries; ++query) {
        const Vec3 from(unit(state) * 240.0F - 120.0F, 0.0F, unit(state) * 240.0F - 120.0F);
        const Vec3 to(unit(state) * 240.0F - 120.0F, 0.0F, unit(state) * 240.0F - 120.0F);
        const auto one_start = std::chrono::steady_clock::now();
        const auto path = grid->find_path(from, to);
        const double one_ms = milliseconds_since(one_start);
        longest_ms = one_ms > longest_ms ? one_ms : longest_ms;
        (path.has_value() ? found : none) += 1;
    }
    const double total_ms = milliseconds_since(paths_start);
    std::println("{} paths ({} found, {} none): {} ms each on average, {} ms the slowest", queries, found, none,
                 total_ms / queries, longest_ms);
    return 0;
}

int main() {
    try {
        return run();
    } catch (...) {
        return 1;
    }
}
