#include "retreat_engine_core/script_constructs.hpp"

#include "retreat_engine_api/command_line.hpp"
#include "retreat_engine_api/command_parse.hpp"

namespace retreat::engine_core {

using engine_api::parse_command_value;
using engine_api::split_once_white_space;
using engine_api::trim_start_white_space;
using engine_api::trim_white_space;

namespace {

constexpr std::string_view repeat_until_usage =
    "usage: repeat_until <max_runs> <every_ticks> <condition line...> do <action line...>";

std::string with_usage(const std::string& message) {
    return message + "; " + std::string(repeat_until_usage);
}

// A whole number above 0, as Rust's `parse::<u32>().ok().filter(|n| *n > 0)`.
std::optional<std::uint32_t> positive_number(std::string_view text) {
    const auto parsed = parse_command_value<std::uint32_t>(text);
    if (!parsed || *parsed == 0) {
        return std::nullopt;
    }
    return *parsed;
}

}  // namespace

std::optional<std::string_view> keyword_rest(std::string_view text, std::string_view keyword) {
    const std::string_view trimmed = trim_start_white_space(text);
    if (!trimmed.starts_with(keyword)) {
        return std::nullopt;
    }
    const std::string_view rest = trimmed.substr(keyword.size());
    if (!rest.empty() && trim_start_white_space(rest).size() == rest.size()) {
        return std::nullopt;  // the keyword is only a prefix of a longer word
    }
    return trim_white_space(rest);
}

std::expected<RepeatUntilLine, std::string> parse_repeat_until(std::string_view rest) {
    // Rust: rest.splitn(3, char::is_whitespace): at most three parts, each cut at ONE whitespace character.
    const auto first = split_once_white_space(rest);
    const auto second = first ? split_once_white_space(first->after) : std::nullopt;
    if (!first || !second) {
        return std::unexpected(with_usage("`repeat_until` needs a run limit, a tick spacing and two command lines"));
    }
    const std::string_view max_text = first->before;
    const std::string_view every_text = second->before;
    const std::string_view lines = second->after;
    const auto max_runs = positive_number(max_text);
    if (!max_runs) {
        return std::unexpected(
            with_usage("`repeat_until` run limit `" + std::string(max_text) + "` is not a whole number above 0"));
    }
    const auto every_ticks = positive_number(every_text);
    if (!every_ticks) {
        return std::unexpected(with_usage("`repeat_until` spacing `" + std::string(every_text) +
                                          "` is not a whole number of ticks above 0"));
    }
    const std::size_t split = lines.find(repeat_until_do);
    if (split == std::string_view::npos) {
        return std::unexpected(with_usage("`repeat_until` needs ` do ` between the condition and the action"));
    }
    const std::string_view condition = trim_white_space(lines.substr(0, split));
    const std::string_view action = trim_white_space(lines.substr(split + repeat_until_do.size()));
    if (condition.empty() || action.empty()) {
        return std::unexpected(with_usage("`repeat_until` needs a condition before ` do ` and an action after it"));
    }
    return RepeatUntilLine{.max_runs = *max_runs,
                           .every_ticks = *every_ticks,
                           .condition = std::string(condition),
                           .action = std::string(action)};
}

RepeatUntilStep repeat_until_step(bool condition_holds, const std::optional<RepeatUntilState>& state,
                                  std::uint32_t max_runs, std::uint32_t every_ticks) {
    if (condition_holds) {
        return RepeatUntilStep::Done;
    }
    if (!state) {
        return RepeatUntilStep::Run;
    }
    if (state->ticks_since_run < every_ticks) {
        return RepeatUntilStep::Wait;
    }
    if (state->runs >= max_runs) {
        return RepeatUntilStep::GiveUp;
    }
    return RepeatUntilStep::Run;
}

}  // namespace retreat::engine_core
