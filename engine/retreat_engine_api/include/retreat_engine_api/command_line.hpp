// Splits one line of command text into a command id and its arguments.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace retreat::engine_api {

// `wait 3` becomes id `wait` and args `["3"]`.
struct ParsedCommandLine {
    std::string id;
    std::vector<std::string> args;

    [[nodiscard]] bool operator==(const ParsedCommandLine&) const = default;
};

// A line whose first non-space character is this is a comment.
inline constexpr char command_comment_prefix = '#';

// Splits `line` on whitespace (Unicode White_Space, like Rust's `trim` and `split_whitespace`; the line is UTF-8).
// nullopt for a blank line or a comment line, which are not commands. Arguments cannot contain spaces (there is
// no quoting, and `#` after the id is an ordinary argument).
[[nodiscard]] std::optional<ParsedCommandLine> parse_command_line(std::string_view line);

// `text` without leading and trailing Unicode White_Space (Rust's `str::trim`).
[[nodiscard]] std::string_view trim_white_space(std::string_view text);
// `text` without leading Unicode White_Space (Rust's `str::trim_start`).
[[nodiscard]] std::string_view trim_start_white_space(std::string_view text);

struct SplitText {
    std::string_view before;
    std::string_view after;
};

// Splits at the FIRST single white-space character (not a run of them): "a  b" gives "a" and " b". Rust's
// `split_once(char::is_whitespace)`; the script constructs `wait_until` and `repeat_until` parse with it.
// nullopt when there is no white space.
[[nodiscard]] std::optional<SplitText> split_once_white_space(std::string_view text);

}  // namespace retreat::engine_api
