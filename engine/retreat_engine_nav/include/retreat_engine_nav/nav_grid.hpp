// Navigation for AI (port of `navigation.rs`, crawler plan CE4): paths on a grid made from the map's fixed boxes.
//
// A NavGrid covers a rectangle of floor (x and z) at one floor height, cut into square cells. A cell is blocked
// when a fixed box stands in it: the box reaches above the floor by more than the agent's step height and below
// the agent's head, and it touches the cell grown by the agent's radius (so a path keeps the agent's body clear
// of walls). `find_path` is A* over the eight neighbours (no cutting of blocked corners), shortened to the
// fewest straight legs that stay on walkable cells. Everything is pure and deterministic (integer costs, ties by
// cell index, no unordered containers), so a server and a replay find the same path, and the results equal the
// frozen Rust build's (migration/reference/values/nav_grid.json is the golden file).
//
// Limits: one floor height per grid (no stairs or bridges), boxes only, no moving obstacles. The Rust helper
// `nav_boxes_from_world` reads physics bodies and comes with the physics port, not with this library.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/vec2.hpp"
#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_nav {

// The navigation API speaks CoreSDK's value types.
using coresdk_math::UVec2;
using coresdk_math::Vec2;
using coresdk_math::Vec3;

// What a grid covers and for which agent (metres).
struct NavGridSettings {
    Vec2 min;              // Smallest x and z covered.
    Vec2 max;              // Largest x and z covered.
    float cell = 0.5F;     // Side of one cell.
    float floor_y = 0.0F;  // Height of the floor the agents walk on.
    float agent_radius = 0.0F;
    float agent_height = 0.0F;
    float step_height = 0.0F;  // Anything lower than this above the floor is walked over.
};

// Most cells one grid may have (memory and search time stay small).
inline constexpr std::size_t max_nav_cells = 262144;

enum class NavErrorCode : std::uint8_t {
    // A field of NavGridSettings is out of range; the message names it.
    InvalidSettings
};

struct NavError {
    NavErrorCode code = NavErrorCode::InvalidSettings;
    // What is wrong, naming the field and what to do (the texts of the Rust build).
    std::string message;

    NavError() = default;
    NavError(NavErrorCode error_code, std::string text) : code(error_code), message(std::move(text)) {}

    [[nodiscard]] bool operator==(const NavError&) const = default;
};

// An axis-aligned box: smallest and largest corner.
struct NavBox {
    Vec3 min;
    Vec3 max;

    constexpr NavBox() = default;
    constexpr NavBox(const Vec3& min_corner, const Vec3& max_corner) : min(min_corner), max(max_corner) {}
};

// Succeeds when every field of `settings` is usable; otherwise says which one is not.
[[nodiscard]] std::expected<void, NavError> validate_nav_settings(const NavGridSettings& settings);

// A walkability grid (see the file comment). A value: copy it freely.
class NavGrid {
public:
    // A grid from boxes. Fails with the first problem of `validate_nav_settings`.
    [[nodiscard]] static std::expected<NavGrid, NavError> from_boxes(const NavGridSettings& settings,
                                                                     const std::vector<NavBox>& boxes);

    [[nodiscard]] const NavGridSettings& settings() const {
        return settings_;
    }
    [[nodiscard]] std::uint32_t columns() const {
        return columns_;
    }
    [[nodiscard]] std::uint32_t rows() const {
        return rows_;
    }

    // The cell `position` (any height) is in, if inside the grid.
    [[nodiscard]] std::optional<UVec2> cell_of(const Vec3& position) const;
    // The middle of a cell, at floor height.
    [[nodiscard]] Vec3 center(const UVec2& cell) const;
    [[nodiscard]] bool is_walkable(const UVec2& cell) const;
    // Whether `position` is on a walkable cell.
    [[nodiscard]] bool is_walkable_at(const Vec3& position) const;
    // Whether the straight line from `from` to `to` stays on walkable cells (sampled every quarter cell).
    [[nodiscard]] bool line_is_clear(const Vec3& from, const Vec3& to) const;
    // The points to walk through from `from` to `to` (floor height, the last one `to` on the floor), or nullopt
    // when either end is not on a walkable cell or no path exists. The first leg starts at `from`, which is not
    // listed.
    [[nodiscard]] std::optional<std::vector<Vec3>> find_path(const Vec3& from, const Vec3& to) const;

private:
    NavGrid(const NavGridSettings& settings, std::uint32_t columns, std::uint32_t rows);

    [[nodiscard]] std::size_t index_of(const UVec2& cell) const;
    [[nodiscard]] UVec2 cell_at(std::size_t index) const;
    [[nodiscard]] std::optional<std::vector<std::size_t>> search(const UVec2& start, const UVec2& goal) const;
    [[nodiscard]] std::vector<Vec3> shorten(const Vec3& from, std::vector<Vec3> points, const Vec3& goal) const;

    NavGridSettings settings_;
    std::uint32_t columns_ = 0;
    std::uint32_t rows_ = 0;
    // Row by row (z), then column (x). A byte per cell (not vector<bool>): plain and fast to read.
    std::vector<std::uint8_t> blocked_;
};

// The horizontal distance a path walks from `from` through `points`.
[[nodiscard]] float path_length(const Vec3& from, const std::vector<Vec3>& points);

}  // namespace retreat::engine_nav
