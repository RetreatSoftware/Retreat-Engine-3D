// A port of serde_json 1.0.154's `from_str::<Value>` (the parts a Value needs): same accepted text, same error
// messages, same line and column. Positions are byte counts: `line` counts '\n', `column` is the bytes since the
// last '\n'. `error()` reports at the current index (a byte already consumed), `peek_error()` one byte further (the
// byte not yet consumed), as in serde's `Deserializer::error` and `peek_error`.
//
// One deliberate difference: serde_json without its `float_roundtrip` feature parses a decimal as a significand times
// or divided by a power of ten in f64, which is off by one unit in the last place for about one text in five written by
// serde itself (measured 2026-12-11 on 11208 texts). This parser always rounds correctly (std::from_chars), so a file
// written from a shortest-form double reads back to that double and writes back identically; Rust re-reading the same
// file may hold a neighbouring double. Control flow: a malformed text throws ParseFailure inside this file only; it is
// caught at the entry point and returned as a JsonError, so no exception ever reaches a caller.
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_store {

namespace {

// A scalar as a Json. (`return Json(x)` is flagged by tidy, and `return {x}` would pick nlohmann's initializer-list
// constructor and make an array.)
template <typename T>
Json json_value(T&& value) {
    const Json result(std::forward<T>(value));
    return result;
}

// serde_json's `remaining_depth` starts at 128 and a container fails when it reaches 0.
constexpr int recursion_limit = 128;

enum class Syntax : std::uint8_t {
    EofWhileParsingList,
    EofWhileParsingObject,
    EofWhileParsingString,
    EofWhileParsingValue,
    ExpectedColon,
    ExpectedListCommaOrEnd,
    ExpectedObjectCommaOrEnd,
    ExpectedSomeIdent,
    ExpectedSomeValue,
    InvalidEscape,
    InvalidNumber,
    NumberOutOfRange,
    ControlCharacterWhileParsingString,
    KeyMustBeAString,
    LoneLeadingSurrogateInHexEscape,
    TrailingComma,
    TrailingCharacters,
    UnexpectedEndOfHexEscape,
    RecursionLimitExceeded
};

const char* syntax_text(Syntax code) {
    switch (code) {
        case Syntax::EofWhileParsingList:
            return "EOF while parsing a list";
        case Syntax::EofWhileParsingObject:
            return "EOF while parsing an object";
        case Syntax::EofWhileParsingString:
            return "EOF while parsing a string";
        case Syntax::EofWhileParsingValue:
            return "EOF while parsing a value";
        case Syntax::ExpectedColon:
            return "expected `:`";
        case Syntax::ExpectedListCommaOrEnd:
            return "expected `,` or `]`";
        case Syntax::ExpectedObjectCommaOrEnd:
            return "expected `,` or `}`";
        case Syntax::ExpectedSomeIdent:
            return "expected ident";
        case Syntax::ExpectedSomeValue:
            return "expected value";
        case Syntax::InvalidEscape:
            return "invalid escape";
        case Syntax::InvalidNumber:
            return "invalid number";
        case Syntax::NumberOutOfRange:
            return "number out of range";
        case Syntax::ControlCharacterWhileParsingString:
            return "control character (\\u0000-\\u001F) found while parsing a string";
        case Syntax::KeyMustBeAString:
            return "key must be a string";
        case Syntax::LoneLeadingSurrogateInHexEscape:
            return "lone leading surrogate in hex escape";
        case Syntax::TrailingComma:
            return "trailing comma";
        case Syntax::TrailingCharacters:
            return "trailing characters";
        case Syntax::UnexpectedEndOfHexEscape:
            return "unexpected end of hex escape";
        case Syntax::RecursionLimitExceeded:
            return "recursion limit exceeded";
    }
    return "";
}

// Thrown inside the parser only, caught at the entry point (a parse never lets it out).
struct ParseFailure {
    std::string message;
};

bool is_digit(char byte) {
    return byte >= '0' && byte <= '9';
}

void push_utf8(std::uint32_t code_point, std::string& out) {
    if (code_point < 0x80U) {
        out += static_cast<char>(code_point);
    } else if (code_point < 0x800U) {
        out += static_cast<char>(0xC0U | (code_point >> 6U));
        out += static_cast<char>(0x80U | (code_point & 0x3FU));
    } else if (code_point < 0x10000U) {
        out += static_cast<char>(0xE0U | (code_point >> 12U));
        out += static_cast<char>(0x80U | ((code_point >> 6U) & 0x3FU));
        out += static_cast<char>(0x80U | (code_point & 0x3FU));
    } else {
        out += static_cast<char>(0xF0U | (code_point >> 18U));
        out += static_cast<char>(0x80U | ((code_point >> 12U) & 0x3FU));
        out += static_cast<char>(0x80U | ((code_point >> 6U) & 0x3FU));
        out += static_cast<char>(0x80U | (code_point & 0x3FU));
    }
}

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    Json parse_document() {
        Json value = parse_value();
        // serde's `end()`: only whitespace may follow.
        if (parse_whitespace().has_value()) {
            peek_error(Syntax::TrailingCharacters);
        }
        return value;
    }

private:
    // ---- positions and errors ----
    [[nodiscard]] std::string position_text(std::size_t index) const {
        const std::string_view before = text_.substr(0, index);
        const std::size_t last_newline = before.rfind('\n');
        const std::size_t start_of_line = last_newline == std::string_view::npos ? 0 : last_newline + 1;
        const auto lines = 1 + static_cast<std::size_t>(std::count(
                                   before.begin(), before.begin() + static_cast<std::ptrdiff_t>(start_of_line), '\n'));
        return " at line " + std::to_string(lines) + " column " + std::to_string(index - start_of_line);
    }

    [[noreturn]] void error(Syntax code) const {
        throw ParseFailure{std::string(syntax_text(code)) + position_text(index_)};
    }

    [[noreturn]] void peek_error(Syntax code) const {
        throw ParseFailure{std::string(syntax_text(code)) + position_text(std::min(text_.size(), index_ + 1))};
    }

    // ---- bytes ----
    [[nodiscard]] std::optional<char> peek() const {
        if (index_ < text_.size()) {
            return text_[index_];
        }
        return std::nullopt;
    }

    // The next byte or '\0' at the end (serde's peek_or_null).
    [[nodiscard]] char peek_or_null() const {
        return index_ < text_.size() ? text_[index_] : '\0';
    }

    std::optional<char> next_char() {
        if (index_ < text_.size()) {
            return text_[index_++];
        }
        return std::nullopt;
    }

    void eat_char() {
        ++index_;
    }

    std::optional<char> parse_whitespace() {
        while (true) {
            const auto byte = peek();
            if (byte && (*byte == ' ' || *byte == '\n' || *byte == '\t' || *byte == '\r')) {
                eat_char();
            } else {
                return byte;
            }
        }
    }

    // ---- values ----
    Json parse_value() {
        const auto peeked = parse_whitespace();
        if (!peeked) {
            peek_error(Syntax::EofWhileParsingValue);
        }
        switch (*peeked) {
            case 'n':
                eat_char();
                parse_ident("ull");
                return json_value(nullptr);
            case 't':
                eat_char();
                parse_ident("rue");
                return json_value(true);
            case 'f':
                eat_char();
                parse_ident("alse");
                return json_value(false);
            case '-':
                eat_char();
                return parse_number(false);
            case '"':
                eat_char();
                return json_value(parse_string());
            case '[':
                return parse_array();
            case '{':
                return parse_object();
            default:
                if (is_digit(*peeked)) {
                    return parse_number(true);
                }
                peek_error(Syntax::ExpectedSomeValue);
        }
    }

    void parse_ident(std::string_view rest) {
        for (const char expected : rest) {
            const auto next = next_char();
            if (!next) {
                error(Syntax::EofWhileParsingValue);
            }
            if (*next != expected) {
                error(Syntax::ExpectedSomeIdent);
            }
        }
    }

    void enter_container() {
        --remaining_depth_;
        if (remaining_depth_ == 0) {
            // serde checks before eating the bracket and reports one byte ahead: the same column as now.
            error(Syntax::RecursionLimitExceeded);
        }
    }

    Json parse_array() {
        eat_char();  // '['
        enter_container();
        Json array = Json::array();
        bool first = true;
        while (true) {
            const auto peeked = parse_whitespace();
            if (!peeked) {
                peek_error(Syntax::EofWhileParsingList);
            }
            if (*peeked == ']') {
                eat_char();
                break;
            }
            if (first) {
                first = false;
            } else if (*peeked == ',') {
                eat_char();
                const auto after = parse_whitespace();
                if (after == ']') {
                    peek_error(Syntax::TrailingComma);
                }
                if (!after) {
                    peek_error(Syntax::EofWhileParsingValue);
                }
            } else {
                peek_error(Syntax::ExpectedListCommaOrEnd);
            }
            array.push_back(parse_value());
        }
        ++remaining_depth_;
        return array;
    }

    Json parse_object() {
        eat_char();  // '{'
        enter_container();
        Json object = Json::object();
        bool first = true;
        while (true) {
            const auto peeked = parse_whitespace();
            if (!peeked) {
                peek_error(Syntax::EofWhileParsingObject);
            }
            if (*peeked == '}') {
                eat_char();
                break;
            }
            if (first) {
                first = false;
                if (*peeked != '"') {
                    peek_error(Syntax::KeyMustBeAString);
                }
            } else if (*peeked == ',') {
                eat_char();
                const auto after = parse_whitespace();
                if (!after) {
                    peek_error(Syntax::EofWhileParsingValue);
                }
                if (*after == '}') {
                    peek_error(Syntax::TrailingComma);
                }
                if (*after != '"') {
                    peek_error(Syntax::KeyMustBeAString);
                }
            } else {
                peek_error(Syntax::ExpectedObjectCommaOrEnd);
            }
            eat_char();  // the key's opening quote
            std::string key = parse_string();
            const auto colon = parse_whitespace();
            if (!colon) {
                peek_error(Syntax::EofWhileParsingObject);
            }
            if (*colon != ':') {
                peek_error(Syntax::ExpectedColon);
            }
            eat_char();
            object[std::move(key)] = parse_value();  // a repeated key keeps the last value, as serde does
        }
        ++remaining_depth_;
        return object;
    }

    // ---- numbers ----
    Json parse_number(bool positive) {
        const std::size_t digits_begin = index_;
        const auto first = next_char();
        if (!first) {
            error(Syntax::EofWhileParsingValue);
        }
        std::uint64_t significand = 0;
        bool overflowed = false;
        if (*first == '0') {
            if (is_digit(peek_or_null())) {
                peek_error(Syntax::InvalidNumber);
            }
        } else if (*first >= '1' && *first <= '9') {
            significand = static_cast<std::uint64_t>(*first - '0');
            while (is_digit(peek_or_null())) {
                const auto digit = static_cast<std::uint64_t>(peek_or_null() - '0');
                if (!overflowed) {
                    if (significand > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) {
                        overflowed = true;
                    } else {
                        significand = significand * 10 + digit;
                    }
                }
                eat_char();
            }
        } else {
            error(Syntax::InvalidNumber);
        }
        bool is_float = overflowed;
        if (peek_or_null() == '.') {
            is_float = true;
            eat_char();
            std::size_t fraction_digits = 0;
            while (is_digit(peek_or_null())) {
                eat_char();
                ++fraction_digits;
            }
            if (fraction_digits == 0) {
                peek_error(peek() ? Syntax::InvalidNumber : Syntax::EofWhileParsingValue);
            }
        }
        if (peek_or_null() == 'e' || peek_or_null() == 'E') {
            is_float = true;
            eat_char();
            if (peek_or_null() == '+' || peek_or_null() == '-') {
                eat_char();
            }
            const auto exponent_digit = next_char();
            if (!exponent_digit) {
                error(Syntax::EofWhileParsingValue);
            }
            if (!is_digit(*exponent_digit)) {
                error(Syntax::InvalidNumber);
            }
            while (is_digit(peek_or_null())) {
                eat_char();
            }
        }
        if (!is_float) {
            return integer_value(positive, significand);
        }
        return float_value(positive, text_.substr(digits_begin, index_ - digits_begin));
    }

    // serde: a negative zero or a negative number below i64::MIN is a float.
    static Json integer_value(bool positive, std::uint64_t significand) {
        constexpr std::uint64_t i64_min_magnitude = std::uint64_t{1} << 63U;
        if (positive) {
            return json_value(significand);
        }
        if (significand == 0) {
            return json_value(-0.0);
        }
        if (significand <= i64_min_magnitude) {
            return json_value(static_cast<std::int64_t>(0 - significand));
        }
        return json_value(-static_cast<double>(significand));
    }

    // Offset (in `digits`) of the exponent digit at which serde's i32 exponent would overflow, if any.
    static std::optional<std::size_t> exponent_overflow_offset(std::string_view digits, std::size_t exponent_at) {
        std::size_t offset = exponent_at + 1;
        if (offset < digits.size() && (digits[offset] == '+' || digits[offset] == '-')) {
            ++offset;
        }
        long long exponent = 0;
        for (; offset < digits.size(); ++offset) {
            const int digit = digits[offset] - '0';
            constexpr long long limit = 214'748'364;  // i32::MAX / 10
            if (exponent >= limit && (exponent > limit || digit > 7)) {
                return offset;
            }
            exponent = exponent * 10 + digit;
        }
        return std::nullopt;
    }

    // The exponent digits after `e` (sign included) as a number, saturated at +-exponent_saturation: serde stops
    // counting at i32::MAX, and any exponent this large is out of range or zero for every significand anyway.
    static long long saturated_exponent(std::string_view tail) {
        bool negative = false;
        if (!tail.empty() && (tail.front() == '+' || tail.front() == '-')) {
            negative = tail.front() == '-';
            tail.remove_prefix(1);
        }
        long long magnitude = 0;
        for (const char digit : tail) {
            magnitude = std::min(magnitude * 10 + (digit - '0'), exponent_saturation);
        }
        return negative ? -magnitude : magnitude;
    }

    static constexpr long long exponent_saturation = 1'000'000'000'000LL;

    Json float_value(bool positive, std::string_view digits) {
        const std::size_t exponent_at = digits.find_first_of("eE");
        if (exponent_at != std::string_view::npos) {
            if (const auto overflow_at = exponent_overflow_offset(digits, exponent_at)) {
                // serde counts the exponent in an i32 and gives up at the digit that overflows it: a non-zero
                // significand with a positive exponent is out of range (reported at that digit), anything else is zero.
                const bool significand_is_zero =
                    digits.substr(0, exponent_at).find_first_of("123456789") == std::string_view::npos;
                const bool negative_exponent = digits[exponent_at + 1] == '-';
                if (!significand_is_zero && !negative_exponent) {
                    index_ = index_ - digits.size() + *overflow_at;
                    peek_error(Syntax::NumberOutOfRange);
                }
                return json_value(positive ? 0.0 : -0.0);
            }
        }
        const std::string token = (positive ? "" : "-") + std::string(digits);
        double value = 0.0;
        const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
        if (result.ec == std::errc::result_out_of_range) {
            // Too big (an error, as serde's `is_infinite` check) or too small (zero).
            if (decimal_exponent_of(digits) > 0) {
                error(Syntax::NumberOutOfRange);
            }
            value = positive ? 0.0 : -0.0;
        }
        return json_value(value);
    }

    // The decimal exponent of the first non-zero digit of a number token (`12.5e3` -> 4); very negative when the
    // significand is zero. The exponent here is below 100000 in magnitude.
    static long long decimal_exponent_of(std::string_view digits) {
        long long position = 0;  // digits before the point seen so far
        bool seen_point = false;
        constexpr long long none = std::numeric_limits<long long>::min();
        long long first_digit_position = none;
        long long integer_digits = 0;
        std::size_t index = 0;
        for (; index < digits.size() && digits[index] != 'e' && digits[index] != 'E'; ++index) {
            const char byte = digits[index];
            if (byte == '.') {
                seen_point = true;
                continue;
            }
            if (!seen_point) {
                ++integer_digits;
            }
            if (first_digit_position == none && byte != '0') {
                first_digit_position = position;
            }
            ++position;
        }
        if (first_digit_position == none) {
            return none;
        }
        const long long exponent = index < digits.size() ? saturated_exponent(digits.substr(index + 1)) : 0;
        return integer_digits - 1 - first_digit_position + exponent;
    }

    // ---- strings ----
    // The opening quote is consumed. Returns the text; ends after the closing quote.
    std::string parse_string() {
        std::string out;
        while (true) {
            if (index_ == text_.size()) {
                error(Syntax::EofWhileParsingString);
            }
            const char byte = text_[index_];
            if (byte == '"') {
                ++index_;
                return out;
            }
            if (byte == '\\') {
                ++index_;
                parse_escape(out);
            } else if (static_cast<unsigned char>(byte) < 0x20) {
                ++index_;
                error(Syntax::ControlCharacterWhileParsingString);
            } else {
                out += byte;
                ++index_;
            }
        }
    }

    char next_or_eof() {
        const auto next = next_char();
        if (!next) {
            error(Syntax::EofWhileParsingString);
        }
        return *next;
    }

    char peek_or_eof() {
        const auto next = peek();
        if (!next) {
            error(Syntax::EofWhileParsingString);
        }
        return *next;
    }

    void parse_escape(std::string& out) {
        switch (next_or_eof()) {
            case '"':
                out += '"';
                break;
            case '\\':
                out += '\\';
                break;
            case '/':
                out += '/';
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u':
                parse_unicode_escape(out);
                break;
            default:
                error(Syntax::InvalidEscape);
        }
    }

    std::uint32_t decode_hex_escape() {
        std::uint32_t value = 0;
        bool valid = true;
        for (int index = 0; index < 4; ++index) {
            const char byte = next_or_eof();
            std::uint32_t digit = 0;
            if (byte >= '0' && byte <= '9') {
                digit = static_cast<std::uint32_t>(byte - '0');
            } else if (byte >= 'a' && byte <= 'f') {
                digit = static_cast<std::uint32_t>(byte - 'a' + 10);
            } else if (byte >= 'A' && byte <= 'F') {
                digit = static_cast<std::uint32_t>(byte - 'A' + 10);
            } else {
                valid = false;
            }
            value = value * 16 + digit;
        }
        if (!valid) {
            error(Syntax::InvalidEscape);
        }
        return value;
    }

    void parse_unicode_escape(std::string& out) {
        std::uint32_t unit = decode_hex_escape();
        if (unit >= 0xDC00U && unit <= 0xDFFFU) {
            error(Syntax::LoneLeadingSurrogateInHexEscape);  // actually a trailing surrogate, as serde words it
        }
        if (unit < 0xD800U || unit > 0xDBFFU) {
            push_utf8(unit, out);
            return;
        }
        // A leading surrogate: a `\u` trailing surrogate must follow.
        if (peek_or_eof() != '\\') {
            eat_char();
            error(Syntax::UnexpectedEndOfHexEscape);
        }
        eat_char();
        if (peek_or_eof() != 'u') {
            eat_char();
            error(Syntax::UnexpectedEndOfHexEscape);
        }
        eat_char();
        const std::uint32_t trailing = decode_hex_escape();
        if (trailing < 0xDC00U || trailing > 0xDFFFU) {
            error(Syntax::LoneLeadingSurrogateInHexEscape);
        }
        push_utf8((((unit - 0xD800U) << 10U) | (trailing - 0xDC00U)) + 0x10000U, out);
    }

    std::string_view text_;
    std::size_t index_ = 0;
    int remaining_depth_ = recursion_limit;
};

}  // namespace

bool is_valid_utf8(std::string_view text) {
    std::size_t index = 0;
    while (index < text.size()) {
        const auto lead = static_cast<unsigned char>(text[index]);
        std::size_t extra = 0;
        std::uint32_t minimum = 0;
        std::uint32_t code_point = 0;
        if (lead < 0x80U) {
            ++index;
            continue;
        }
        if (lead >= 0xC2U && lead <= 0xDFU) {
            extra = 1;
            minimum = 0x80U;
            code_point = lead & 0x1FU;
        } else if (lead >= 0xE0U && lead <= 0xEFU) {
            extra = 2;
            minimum = 0x800U;
            code_point = lead & 0x0FU;
        } else if (lead >= 0xF0U && lead <= 0xF4U) {
            extra = 3;
            minimum = 0x10000U;
            code_point = lead & 0x07U;
        } else {
            return false;
        }
        if (index + extra >= text.size()) {
            return false;
        }
        for (std::size_t offset = 1; offset <= extra; ++offset) {
            const auto continuation = static_cast<unsigned char>(text[index + offset]);
            if ((continuation & 0xC0U) != 0x80U) {
                return false;
            }
            code_point = (code_point << 6U) | (continuation & 0x3FU);
        }
        if (code_point < minimum || code_point > 0x10FFFFU || (code_point >= 0xD800U && code_point <= 0xDFFFU)) {
            return false;
        }
        index += extra + 1;
    }
    return true;
}

std::expected<Json, JsonError> parse_json_text(std::string_view text) {
    if (!is_valid_utf8(text)) {
        return std::unexpected(JsonError{.code = JsonErrorCode::InvalidUtf8, .message = "the text is not valid UTF-8"});
    }
    try {
        Parser parser(text);
        return parser.parse_document();
    } catch (const ParseFailure& failure) {
        return std::unexpected(JsonError{.code = JsonErrorCode::Syntax, .message = failure.message});
    }
}

}  // namespace retreat::engine_store
