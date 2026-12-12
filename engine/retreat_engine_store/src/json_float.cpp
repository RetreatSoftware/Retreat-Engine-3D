// Float text as zmij 1.0.23 (serde_json's formatter): the shortest digits that read back to the same double, in plain
// notation when the decimal exponent of the first digit is -5..=15 (a whole number gets ".0"), else "d.ddde+XX" /
// "e-X" with the exponent unpadded. The digits come from std::to_chars (shortest round trip in the MSVC STL and in
// libc++, the same digits as zmij: both pick the closest of the shortest); only the layout is ours.
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>

#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_store {

namespace {

constexpr int plain_exponent_min = -5;
constexpr int plain_exponent_max = 15;

struct Decimal {
    std::string digits;  // no dot, no leading zero (the value is 0.<digits> * 10^(exponent + 1))
    int exponent = 0;    // the decimal exponent of the first digit
};

// Splits "d.ddde+XX" (what to_chars writes in scientific form) into digits and exponent.
Decimal split_scientific(const char* begin, const char* end) {
    Decimal decimal;
    const char* cursor = begin;
    for (; cursor != end && *cursor != 'e'; ++cursor) {
        if (*cursor != '.') {
            decimal.digits.push_back(*cursor);
        }
    }
    int exponent = 0;
    if (cursor != end) {
        ++cursor;  // 'e'
        const char* exponent_begin = cursor;
        if (cursor != end && *cursor == '+') {
            ++exponent_begin;  // from_chars takes no '+'
        }
        std::from_chars(exponent_begin, end, exponent);
    }
    decimal.exponent = exponent;
    return decimal;
}

}  // namespace

std::string format_json_f64(double value) {
    const bool negative = std::signbit(value);
    std::string text = negative ? "-" : "";
    if (value == 0.0) {
        return text + "0.0";
    }
    char buffer[64];  // NOLINT(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays): to_chars needs a buffer
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), std::abs(value), std::chars_format::scientific);
    const Decimal decimal = split_scientific(buffer, result.ptr);
    const std::string& digits = decimal.digits;
    const int exponent = decimal.exponent;
    const int count = static_cast<int>(digits.size());
    if (exponent >= plain_exponent_min && exponent <= plain_exponent_max) {
        if (count - 1 <= exponent) {
            // 1234e7 -> 12340000000.0
            text += digits;
            text.append(static_cast<std::size_t>(exponent + 1 - count), '0');
            text += ".0";
        } else if (exponent >= 0) {
            // 1234e-2 -> 12.34
            text.append(digits, 0, static_cast<std::size_t>(exponent) + 1);
            text += '.';
            text.append(digits, static_cast<std::size_t>(exponent) + 1, std::string::npos);
        } else {
            // 1234e-6 -> 0.001234
            text += "0.";
            text.append(static_cast<std::size_t>(-exponent - 1), '0');
            text += digits;
        }
        return text;
    }
    // 1234e30 -> 1.234e+33
    text += digits[0];
    if (count > 1) {
        text += '.';
        text.append(digits, 1, std::string::npos);
    }
    text += exponent < 0 ? "e-" : "e+";
    text += std::to_string(std::abs(exponent));
    return text;
}

}  // namespace retreat::engine_store
