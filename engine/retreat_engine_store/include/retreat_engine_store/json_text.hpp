// JSON text exactly as the frozen Rust build (serde_json 1.0.154) reads and writes it. Saves and server records are
// stored as JSON text that existing player accounts already have on disk, so reading a file and writing it back must
// give the same bytes. The value type is nlohmann::json with its default sorted object (std::map), which is serde's
// `Value` order (keys by byte). What differs from nlohmann's own dump and parse, and why each is here:
//   - compact output, no trailing newline, floats as zmij prints them ("1.0", "1e+21", "-0.0"), control characters
//     as lowercase \u00xx, everything else (also 0x7f and non-ASCII) as raw UTF-8;
//   - integers stay integers ("5" is a u64, "5.0" a double) and `5` is not equal to `5.0` (`json_equal`);
//   - the parser rejects what serde_json rejects (NaN, leading zeros, trailing commas, trailing characters, more
//     than 127 nested containers) with serde's messages and positions ("EOF while parsing a value at line 1 column 0").
// A module that writes its own document builds a `Json` value and hands it to the store; it never calls `dump()`.
#pragma once

#include <cstdint>
#include <expected>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace retreat::engine_store {

using Json = nlohmann::json;

enum class JsonErrorCode : std::uint8_t {
    // The text is not valid UTF-8 (a Rust String can never hold such text).
    InvalidUtf8,
    // The text is not JSON; the message is serde_json's.
    Syntax
};

struct JsonError {
    JsonErrorCode code = JsonErrorCode::Syntax;
    // For Syntax: serde_json's text, e.g. `expected ident at line 1 column 2`.
    std::string message;

    [[nodiscard]] bool operator==(const JsonError&) const = default;
};

// Parses one JSON document, as `serde_json::from_str::<Value>`. Whitespace around it is allowed (space, \n, \t, \r).
[[nodiscard]] std::expected<Json, JsonError> parse_json_text(std::string_view text);

// The compact text serde_json writes for `value`. A non-finite number (not possible in serde) is written as `null`,
// as serde does when a `Value` is made from one.
[[nodiscard]] std::string write_json_text(const Json& value);

// The text of one finite double, as serde_json's float formatter (zmij) writes it.
[[nodiscard]] std::string format_json_f64(double value);

// Equality as serde's `Value`: a whole number never equals a float (`5` != `5.0`), floats compare by value, objects
// by key and value. (nlohmann's own `==` says 5 == 5.0.)
[[nodiscard]] bool json_equal(const Json& left, const Json& right);

[[nodiscard]] bool is_valid_utf8(std::string_view text);

}  // namespace retreat::engine_store
