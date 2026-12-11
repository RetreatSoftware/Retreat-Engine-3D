// The script-level constructs `wait_until` and `repeat_until`: handled by the runner, not registered commands,
// because a command cannot run another command. This file holds their pure parts (parsing and decisions), tested
// on their own; command_script.cpp runs them.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace retreat::engine_core {

inline constexpr std::string_view wait_until_keyword = "wait_until";
inline constexpr std::string_view repeat_until_keyword = "repeat_until";
// Separates the condition from the action in a `repeat_until` line.
inline constexpr std::string_view repeat_until_do = " do ";

// The text after `keyword` (trimmed) when `text` starts with that whole word, else nullopt.
[[nodiscard]] std::optional<std::string_view> keyword_rest(std::string_view text, std::string_view keyword);

// A parsed `repeat_until <max_runs> <every_ticks> <condition line...> do <action line...>`.
struct RepeatUntilLine {
    std::uint32_t max_runs = 0;
    std::uint32_t every_ticks = 0;
    std::string condition;
    std::string action;

    [[nodiscard]] bool operator==(const RepeatUntilLine&) const = default;
};

// Parses the text after `repeat_until`; the error says what is wrong and shows the usage.
[[nodiscard]] std::expected<RepeatUntilLine, std::string> parse_repeat_until(std::string_view rest);

// How far a `repeat_until` line has got: how often its action ran and the ticks since the last run.
struct RepeatUntilState {
    std::uint32_t runs = 0;
    std::uint32_t ticks_since_run = 0;

    [[nodiscard]] bool operator==(const RepeatUntilState&) const = default;
};

// What a `repeat_until` line does on one tick, decided from its state alone.
enum class RepeatUntilStep : std::uint8_t {
    // The condition holds: the line is done.
    Done,
    // Run the action now.
    Run,
    // Wait: the last run is less than `every_ticks` ago.
    Wait,
    // The action ran `max_runs` times, the last `every_ticks` ago, and the condition still fails.
    GiveUp
};

// `state` is nullopt before the first run. The action never runs once the condition holds.
[[nodiscard]] RepeatUntilStep repeat_until_step(bool condition_holds, const std::optional<RepeatUntilState>& state,
                                                std::uint32_t max_runs, std::uint32_t every_ticks);

}  // namespace retreat::engine_core
