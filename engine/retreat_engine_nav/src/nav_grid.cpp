#include "retreat_engine_nav/nav_grid.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <string_view>
#include <system_error>
#include <utility>

namespace retreat::engine_nav {
namespace {

// Cost of a straight and a diagonal step (10 and 14: whole numbers, so every machine agrees).
constexpr std::uint32_t straight_cost = 10;
constexpr std::uint32_t diagonal_cost = 14;

// Rust's `f32 as u32`: saturates, NaN is 0. (A bare cast of an out-of-range float differs by target.)
std::uint32_t saturating_to_u32(float value) {
    if (!(value > 0.0F)) {
        return 0;
    }
    if (value >= 4294967296.0F) {
        return std::numeric_limits<std::uint32_t>::max();
    }
    return static_cast<std::uint32_t>(value);
}

// Rust's `{}` of an f32: the shortest text that reads back as the same value, never an exponent.
std::string display_float(float value) {
    if (std::isnan(value)) {
        return "NaN";
    }
    if (std::isinf(value)) {
        return value < 0.0F ? "-inf" : "inf";
    }
    std::array<char, 400> text{};
    const auto result = std::to_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed);
    return {text.data(), result.ptr};
}

NavError settings_error(std::string message) {
    return {NavErrorCode::InvalidSettings, std::move(message)};
}

// Row `row`, columns `first..last` (inclusive range of cells whose x range may touch [from, to)): a safe
// superset, the exact test is made per cell. Returns false when no cell can touch.
bool candidate_range(float grid_min, float cell, float from, float to, std::uint32_t count, std::uint32_t& first,
                     std::uint32_t& last) {
    // Cell k spans [grid_min + k*cell, grid_min + k*cell + cell). Estimate k, widen by one for rounding.
    const float low = (from - grid_min) / cell;
    const float high = (to - grid_min) / cell;
    if (!(high >= -1.0F) || !(low <= static_cast<float>(count) + 1.0F)) {
        return false;
    }
    const float low_clamped = std::max(low - 1.0F, 0.0F);
    first = std::min(saturating_to_u32(low_clamped), count);
    last = std::min(saturating_to_u32(std::max(high + 1.0F, 0.0F)), count - 1);
    return first <= last;
}

}  // namespace

std::expected<void, NavError> validate_nav_settings(const NavGridSettings& settings) {
    const bool finite_corners = std::isfinite(settings.min.x) && std::isfinite(settings.min.y) &&
                                std::isfinite(settings.max.x) && std::isfinite(settings.max.y);
    if (!(finite_corners && settings.min.x < settings.max.x && settings.min.y < settings.max.y)) {
        return std::unexpected(settings_error("min must be below max on x and z"));
    }
    const std::array<std::pair<const char*, float>, 2> positive = {
        {{"cell", settings.cell}, {"agent_height", settings.agent_height}}};
    for (const auto& [field, value] : positive) {
        if (!(std::isfinite(value) && value > 0.0F)) {
            return std::unexpected(
                settings_error(std::string(field) + " must be more than 0, got " + display_float(value)));
        }
    }
    const std::array<std::pair<const char*, float>, 2> not_negative = {
        {{"agent_radius", settings.agent_radius}, {"step_height", settings.step_height}}};
    for (const auto& [field, value] : not_negative) {
        if (!(std::isfinite(value) && value >= 0.0F)) {
            return std::unexpected(
                settings_error(std::string(field) + " must be 0 or more, got " + display_float(value)));
        }
    }
    if (!std::isfinite(settings.floor_y)) {
        return std::unexpected(settings_error("floor_y must be finite"));
    }
    const float columns = std::ceil((settings.max.x - settings.min.x) / settings.cell);
    const float rows = std::ceil((settings.max.y - settings.min.y) / settings.cell);
    if (columns * rows > static_cast<float>(max_nav_cells)) {
        return std::unexpected(settings_error(display_float(columns * rows) + " cells, more than " +
                                              std::to_string(max_nav_cells) + "; use larger cells or a smaller area"));
    }
    return {};
}

NavGrid::NavGrid(const NavGridSettings& settings, std::uint32_t columns, std::uint32_t rows)
    : settings_(settings),
      columns_(columns),
      rows_(rows),
      blocked_(static_cast<std::size_t>(columns) * rows, std::uint8_t{0}) {}

std::expected<NavGrid, NavError> NavGrid::from_boxes(const NavGridSettings& settings,
                                                     const std::vector<NavBox>& boxes) {
    if (auto valid = validate_nav_settings(settings); !valid) {
        return std::unexpected(valid.error());
    }
    const std::uint32_t columns = saturating_to_u32(std::ceil((settings.max.x - settings.min.x) / settings.cell));
    const std::uint32_t rows = saturating_to_u32(std::ceil((settings.max.y - settings.min.y) / settings.cell));
    NavGrid grid(settings, columns, rows);
    const float low = settings.floor_y + settings.step_height;
    const float high = settings.floor_y + settings.agent_height;
    for (const NavBox& box : boxes) {
        if (box.max.y <= low || box.min.y >= high) {
            continue;
        }
        const float from_x = box.min.x - settings.agent_radius;
        const float from_z = box.min.z - settings.agent_radius;
        const float to_x = box.max.x + settings.agent_radius;
        const float to_z = box.max.z + settings.agent_radius;
        // Only the cells near the box are tested; the test itself is exactly the Rust one.
        std::uint32_t first_column = 0;
        std::uint32_t last_column = 0;
        std::uint32_t first_row = 0;
        std::uint32_t last_row = 0;
        if (!candidate_range(settings.min.x, settings.cell, from_x, to_x, columns, first_column, last_column) ||
            !candidate_range(settings.min.y, settings.cell, from_z, to_z, rows, first_row, last_row)) {
            continue;
        }
        for (std::uint32_t row = first_row; row <= last_row; ++row) {
            for (std::uint32_t column = first_column; column <= last_column; ++column) {
                const float cell_min_x = settings.min.x + static_cast<float>(column) * settings.cell;
                const float cell_min_z = settings.min.y + static_cast<float>(row) * settings.cell;
                const float cell_max_x = cell_min_x + settings.cell;
                const float cell_max_z = cell_min_z + settings.cell;
                if (cell_min_x < to_x && from_x < cell_max_x && cell_min_z < to_z && from_z < cell_max_z) {
                    grid.blocked_[static_cast<std::size_t>(row) * columns + column] = 1;
                }
            }
        }
    }
    return grid;
}

std::optional<UVec2> NavGrid::cell_of(const Vec3& position) const {
    const float local_x = (position.x - settings_.min.x) / settings_.cell;
    const float local_y = (position.z - settings_.min.y) / settings_.cell;
    if (!(local_x >= 0.0F && local_y >= 0.0F)) {
        return std::nullopt;
    }
    const UVec2 cell(saturating_to_u32(local_x), saturating_to_u32(local_y));
    if (cell.x < columns_ && cell.y < rows_) {
        return cell;
    }
    return std::nullopt;
}

Vec3 NavGrid::center(const UVec2& cell) const {
    const float x = settings_.min.x + (static_cast<float>(cell.x) + 0.5F) * settings_.cell;
    const float z = settings_.min.y + (static_cast<float>(cell.y) + 0.5F) * settings_.cell;
    return {x, settings_.floor_y, z};
}

bool NavGrid::is_walkable(const UVec2& cell) const {
    return cell.x < columns_ && cell.y < rows_ && blocked_[index_of(cell)] == 0;
}

bool NavGrid::is_walkable_at(const Vec3& position) const {
    const auto cell = cell_of(position);
    return cell.has_value() && is_walkable(*cell);
}

bool NavGrid::line_is_clear(const Vec3& from, const Vec3& to) const {
    const float flat_x = to.x - from.x;
    const float flat_z = to.z - from.z;
    const float flat_length = std::sqrt(flat_x * flat_x + flat_z * flat_z);
    const std::uint32_t steps = saturating_to_u32(std::max(std::ceil(flat_length / (settings_.cell * 0.25F)), 1.0F));
    for (std::uint32_t step = 0; step <= steps; ++step) {
        const float t = static_cast<float>(step) / static_cast<float>(steps);
        const Vec3 point(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t);
        if (!is_walkable_at(point)) {
            return false;
        }
    }
    return true;
}

std::size_t NavGrid::index_of(const UVec2& cell) const {
    return static_cast<std::size_t>(cell.y) * columns_ + cell.x;
}

UVec2 NavGrid::cell_at(std::size_t index) const {
    return {static_cast<std::uint32_t>(index % columns_), static_cast<std::uint32_t>(index / columns_)};
}

namespace {

std::uint32_t heuristic(const UVec2& a, const UVec2& b) {
    const std::uint32_t dx = a.x > b.x ? a.x - b.x : b.x - a.x;
    const std::uint32_t dy = a.y > b.y ? a.y - b.y : b.y - a.y;
    return straight_cost * std::max(dx, dy) + (diagonal_cost - straight_cost) * std::min(dx, dy);
}

}  // namespace

std::optional<std::vector<std::size_t>> NavGrid::search(const UVec2& start, const UVec2& goal) const {
    const std::size_t count = blocked_.size();
    std::vector<std::uint32_t> cost(count, std::numeric_limits<std::uint32_t>::max());
    std::vector<std::size_t> came_from(count, std::numeric_limits<std::size_t>::max());
    // Smallest (estimated total cost, cell index) first: a total order, so ties never depend on the heap.
    using Entry = std::pair<std::uint32_t, std::size_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    const std::size_t start_index = index_of(start);
    const std::size_t goal_index = index_of(goal);
    cost[start_index] = 0;
    open.emplace(heuristic(start, goal), start_index);
    // Neighbour order is part of the contract: it decides which of two equal paths is found.
    static constexpr std::array<std::pair<int, int>, 8> neighbours = {
        {{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}}};
    while (!open.empty()) {
        const std::size_t index = open.top().second;
        open.pop();
        if (index == goal_index) {
            std::vector<std::size_t> path{index};
            std::size_t at = index;
            while (at != start_index) {
                at = came_from[at];
                path.push_back(at);
            }
            std::ranges::reverse(path);
            return path;
        }
        const UVec2 cell = cell_at(index);
        for (const auto& [dx, dy] : neighbours) {
            const std::int64_t x = static_cast<std::int64_t>(cell.x) + dx;
            const std::int64_t y = static_cast<std::int64_t>(cell.y) + dy;
            if (x < 0 || y < 0 || std::cmp_greater_equal(x, columns_) || std::cmp_greater_equal(y, rows_)) {
                continue;
            }
            const UVec2 next(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!is_walkable(next)) {
                continue;
            }
            const bool diagonal = dx != 0 && dy != 0;
            // No cutting a blocked corner.
            if (diagonal && (!is_walkable(UVec2(next.x, cell.y)) || !is_walkable(UVec2(cell.x, next.y)))) {
                continue;
            }
            const std::uint32_t step = diagonal ? diagonal_cost : straight_cost;
            const std::size_t next_index = index_of(next);
            const std::uint32_t next_cost = cost[index] + step;
            if (next_cost < cost[next_index]) {
                cost[next_index] = next_cost;
                came_from[next_index] = index;
                open.emplace(next_cost + heuristic(next, goal), next_index);
            }
        }
    }
    return std::nullopt;
}

std::vector<Vec3> NavGrid::shorten(const Vec3& from, std::vector<Vec3> points, const Vec3& goal) const {
    if (!points.empty()) {
        points.back() = goal;
    }
    std::vector<Vec3> result;
    Vec3 at(from.x, settings_.floor_y, from.z);
    std::size_t index = 0;
    while (index < points.size()) {
        std::size_t farthest = index;
        for (std::size_t later = points.size(); later-- > index;) {
            if (line_is_clear(at, points[later])) {
                farthest = later;
                break;
            }
        }
        result.push_back(points[farthest]);
        at = points[farthest];
        index = farthest + 1;
    }
    return result;
}

std::optional<std::vector<Vec3>> NavGrid::find_path(const Vec3& from, const Vec3& to) const {
    const auto start = cell_of(from);
    if (!start.has_value() || !is_walkable(*start)) {
        return std::nullopt;
    }
    const auto goal = cell_of(to);
    if (!goal.has_value() || !is_walkable(*goal)) {
        return std::nullopt;
    }
    const Vec3 goal_point(to.x, settings_.floor_y, to.z);
    if (*start == *goal) {
        return std::vector<Vec3>{goal_point};
    }
    const auto found = search(*start, *goal);
    if (!found.has_value()) {
        return std::nullopt;
    }
    std::vector<Vec3> centers;
    centers.reserve(found->size());
    for (const std::size_t index : *found) {
        centers.push_back(center(cell_at(index)));
    }
    return shorten(from, std::move(centers), goal_point);
}

float path_length(const Vec3& from, const std::vector<Vec3>& points) {
    Vec3 at = from;
    float total = 0.0F;
    for (const Vec3& point : points) {
        const float dx = point.x - at.x;
        const float dz = point.z - at.z;
        total += std::sqrt(dx * dx + dz * dz);
        at = point;
    }
    return total;
}

}  // namespace retreat::engine_nav
