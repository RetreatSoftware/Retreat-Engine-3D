// Float text in messages and logs, exactly as Rust's `{}` prints it (the reference outputs are matched by these
// texts): shortest round-trip digits, never an exponent, `NaN`, `inf`, `-inf`. Root rule: never `std::format("{}")`
// or `std::to_string` on a float.
#pragma once

#include <array>
#include <charconv>
#include <cmath>
#include <string>

namespace retreat::engine_api {

[[nodiscard]] inline std::string display_number(float value) {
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

// `decimals` digits after the point (Rust's `{:.3}`).
[[nodiscard]] inline std::string display_fixed(float value, int decimals) {
    if (!std::isfinite(value)) {
        return display_number(value);
    }
    std::array<char, 400> text{};
    const auto result =
        std::to_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed, decimals);
    return {text.data(), result.ptr};
}

}  // namespace retreat::engine_api
