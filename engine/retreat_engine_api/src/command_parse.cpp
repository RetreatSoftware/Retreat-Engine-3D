#include "retreat_engine_api/command_parse.hpp"

#include <charconv>
#include <cstddef>
#include <limits>
#include <type_traits>

namespace retreat::engine_api {

namespace {

constexpr std::string_view empty_float_reason = "cannot parse float from empty string";
constexpr std::string_view invalid_float_reason = "invalid float literal";
constexpr std::string_view empty_integer_reason = "cannot parse integer from empty string";
constexpr std::string_view invalid_digit_reason = "invalid digit found in string";
constexpr std::string_view too_large_reason = "number too large to fit in target type";
constexpr std::string_view too_small_reason = "number too small to fit in target type";

bool is_digit(char character) {
    return character >= '0' && character <= '9';
}

// Whether a decimal float text that std::from_chars reported as out of range is too big (true) or too small
// (false). Only called for a text from_chars already accepted as a number whose value is not zero.
bool out_of_range_text_is_huge(std::string_view text) {
    std::size_t index = 0;
    if (index < text.size() && (text[index] == '-' || text[index] == '+')) {
        ++index;
    }
    bool seen_point = false;
    bool seen_nonzero = false;
    long long integer_digits = 0;
    long long leading_fraction_zeros = 0;
    for (; index < text.size() && text[index] != 'e' && text[index] != 'E'; ++index) {
        const char character = text[index];
        if (character == '.') {
            seen_point = true;
        } else if (!seen_point) {
            seen_nonzero = seen_nonzero || character != '0';
            if (seen_nonzero) {
                ++integer_digits;
            }
        } else if (!seen_nonzero && character == '0') {
            ++leading_fraction_zeros;
        } else {
            seen_nonzero = true;
        }
    }
    long long exponent = 0;
    if (index < text.size()) {
        ++index;  // the 'e'
        if (index < text.size() && text[index] == '+') {
            ++index;
        }
        const auto parsed = std::from_chars(text.data() + index, text.data() + text.size(), exponent);
        if (parsed.ec == std::errc::result_out_of_range) {
            exponent = text[index] == '-' ? -1'000'000'000LL : 1'000'000'000LL;
        }
    }
    const long long magnitude = (integer_digits > 0 ? integer_digits : -leading_fraction_zeros) + exponent;
    return magnitude > 0;
}

template <class Float>
std::expected<Float, std::string> parse_float(std::string_view text) {
    if (text.empty()) {
        return std::unexpected(std::string(empty_float_reason));
    }
    std::string_view number = text;
    if (number.front() == '+') {
        // std::from_chars takes no '+'; Rust takes exactly one, and not before another sign.
        number.remove_prefix(1);
        if (number.empty() || number.front() == '+' || number.front() == '-') {
            return std::unexpected(std::string(invalid_float_reason));
        }
    }
    // Rust rejects the C99 `nan(payload)` form that from_chars accepts.
    if (number.find('(') != std::string_view::npos) {
        return std::unexpected(std::string(invalid_float_reason));
    }
    Float value = 0;
    const char* const end = number.data() + number.size();
    const auto result = std::from_chars(
        number.data(), end, value, std::chars_format::general);  // NOLINT(bugprone-suspicious-stringview-data-usage):
                                                                 // the end pointer carries the size
    if (result.ptr != end || (result.ec != std::errc() && result.ec != std::errc::result_out_of_range)) {
        return std::unexpected(std::string(invalid_float_reason));
    }
    if (result.ec == std::errc::result_out_of_range) {
        // Rust: an overflow is infinity and an underflow is zero (keeping the sign).
        const bool negative = number.front() == '-';
        if (out_of_range_text_is_huge(number)) {
            value = negative ? -std::numeric_limits<Float>::infinity() : std::numeric_limits<Float>::infinity();
        } else {
            value = negative ? Float(-0.0) : Float(0.0);
        }
    }
    return value;
}

template <class Integer>
std::expected<Integer, std::string> parse_integer(std::string_view text) {
    if (text.empty()) {
        return std::unexpected(std::string(empty_integer_reason));
    }
    bool negative = false;
    std::size_t start = 0;
    if (text.front() == '+') {
        start = 1;
    } else if (text.front() == '-' && std::is_signed_v<Integer>) {
        negative = true;
        start = 1;
    }
    const std::string_view digits = text.substr(start);
    std::size_t digit_count = 0;
    while (digit_count < digits.size() && is_digit(digits[digit_count])) {
        ++digit_count;
    }
    if (digit_count == 0) {
        return std::unexpected(std::string(invalid_digit_reason));
    }
    // Rust reports an overflow as soon as the digits so far overflow, before it sees a bad character later.
    std::uint64_t magnitude = 0;
    const char* const first =
        digits.data();  // NOLINT(bugprone-suspicious-stringview-data-usage): size is `digit_count`
    const auto parsed = std::from_chars(first, first + digit_count, magnitude);
    const auto largest = static_cast<std::uint64_t>(std::numeric_limits<Integer>::max());
    const std::uint64_t limit = negative ? largest + 1U : largest;
    if (parsed.ec == std::errc::result_out_of_range || magnitude > limit) {
        return std::unexpected(std::string(negative ? too_small_reason : too_large_reason));
    }
    if (digit_count < digits.size()) {
        return std::unexpected(std::string(invalid_digit_reason));
    }
    if (negative) {
        // magnitude <= max + 1, so the negation is exact: build it from the unsigned value without overflow.
        if (magnitude == limit) {
            return std::numeric_limits<Integer>::min();
        }
        return static_cast<Integer>(-static_cast<std::int64_t>(magnitude));
    }
    return static_cast<Integer>(magnitude);
}

}  // namespace

template <>
std::expected<float, std::string> parse_command_value<float>(std::string_view text) {
    return parse_float<float>(text);
}
template <>
std::expected<double, std::string> parse_command_value<double>(std::string_view text) {
    return parse_float<double>(text);
}
template <>
std::expected<bool, std::string> parse_command_value<bool>(std::string_view text) {
    if (text == "true") {
        return true;
    }
    if (text == "false") {
        return false;
    }
    return std::unexpected(std::string("provided string was not `true` or `false`"));
}
template <>
std::expected<std::string, std::string> parse_command_value<std::string>(std::string_view text) {
    return std::string(text);
}
template <>
std::expected<std::int8_t, std::string> parse_command_value<std::int8_t>(std::string_view text) {
    return parse_integer<std::int8_t>(text);
}
template <>
std::expected<std::int16_t, std::string> parse_command_value<std::int16_t>(std::string_view text) {
    return parse_integer<std::int16_t>(text);
}
template <>
std::expected<std::int32_t, std::string> parse_command_value<std::int32_t>(std::string_view text) {
    return parse_integer<std::int32_t>(text);
}
template <>
std::expected<std::int64_t, std::string> parse_command_value<std::int64_t>(std::string_view text) {
    return parse_integer<std::int64_t>(text);
}
template <>
std::expected<std::uint8_t, std::string> parse_command_value<std::uint8_t>(std::string_view text) {
    return parse_integer<std::uint8_t>(text);
}
template <>
std::expected<std::uint16_t, std::string> parse_command_value<std::uint16_t>(std::string_view text) {
    return parse_integer<std::uint16_t>(text);
}
template <>
std::expected<std::uint32_t, std::string> parse_command_value<std::uint32_t>(std::string_view text) {
    return parse_integer<std::uint32_t>(text);
}
template <>
std::expected<std::uint64_t, std::string> parse_command_value<std::uint64_t>(std::string_view text) {
    return parse_integer<std::uint64_t>(text);
}

}  // namespace retreat::engine_api
