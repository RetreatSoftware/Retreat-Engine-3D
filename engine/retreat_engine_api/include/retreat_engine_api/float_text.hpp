// Rust's `{}` of an f32, for messages that quote numbers: the shortest text that reads back as the same value,
// never an exponent, `NaN` / `inf` / `-inf`.
#pragma once

#include <array>
#include <charconv>
#include <cmath>
#include <string>

namespace retreat::engine_api {

[[nodiscard]] inline std::string float_text(float value) {
    if (std::isnan(value)) {
        return "NaN";
    }
    std::array<char, 64> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed);
    return {buffer.data(), result.ptr};
}

}  // namespace retreat::engine_api
