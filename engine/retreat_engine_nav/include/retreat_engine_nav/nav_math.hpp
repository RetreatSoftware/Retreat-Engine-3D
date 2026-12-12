// Plain value types of the navigation library. They exist only until Retreat-CoreSDK's deterministic math library
// (task P1, `retreat_coresdk_math`) lands: then these three types are replaced by its `Vec2`, `Vec3` and `UVec2`
// (same field names `x`, `y`, `z`), and this file is deleted. Nothing here is a design of its own: it is the
// minimum the port of `navigation.rs` needs.
#pragma once

#include <cstdint>

namespace retreat::engine_nav {

struct Vec2 {
    float x = 0.0F;
    float y = 0.0F;

    constexpr Vec2() = default;
    constexpr Vec2(float x_value, float y_value) : x(x_value), y(y_value) {}

    [[nodiscard]] constexpr bool operator==(const Vec2&) const = default;
};

struct Vec3 {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;

    constexpr Vec3() = default;
    constexpr Vec3(float x_value, float y_value, float z_value) : x(x_value), y(y_value), z(z_value) {}

    [[nodiscard]] constexpr bool operator==(const Vec3&) const = default;
};

// A cell of a grid: column (x) and row (z).
struct UVec2 {
    std::uint32_t x = 0;
    std::uint32_t y = 0;

    constexpr UVec2() = default;
    constexpr UVec2(std::uint32_t x_value, std::uint32_t y_value) : x(x_value), y(y_value) {}

    [[nodiscard]] constexpr bool operator==(const UVec2&) const = default;
};

}  // namespace retreat::engine_nav
