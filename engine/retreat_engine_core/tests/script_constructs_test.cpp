// Ports of the pure `repeat_until` tests of command_script.rs.
#include "retreat_engine_core/script_constructs.hpp"

#include <gtest/gtest.h>

#include <array>

namespace retreat::engine_core {
namespace {

TEST(ScriptConstructs, repeat_until_parses_its_numbers_and_both_lines) {
    const auto parsed = parse_repeat_until("3 106 assert.progress me 1 20 do net.send melee.swing 0 0 0");
    if (!parsed.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(*parsed, (RepeatUntilLine{.max_runs = 3,
                                        .every_ticks = 106,
                                        .condition = "assert.progress me 1 20",
                                        .action = "net.send melee.swing 0 0 0"}));
    const std::array<std::pair<const char*, const char*>, 4> bad_lines = {{{"3 106 assert.x", "needs ` do `"},
                                                                           {"0 106 a do b", "run limit `0`"},
                                                                           {"3 x a do b", "spacing `x`"},
                                                                           {"3", "needs a run limit"}}};
    for (const auto& [bad, says] : bad_lines) {
        const auto error = parse_repeat_until(bad);
        ASSERT_FALSE(error.has_value()) << bad;
        EXPECT_NE(error.error().find(says), std::string::npos) << bad << ": " << error.error();
        EXPECT_NE(error.error().find("usage: repeat_until <max_runs>"), std::string::npos) << error.error();
    }
}

TEST(ScriptConstructs, repeat_until_runs_at_once_then_every_n_ticks_and_gives_up_after_the_last_wait) {
    std::optional<RepeatUntilState> state;
    std::vector<int> ticks_with_a_run;
    std::optional<int> gave_up_at;
    for (int tick = 0; tick < 20; ++tick) {
        const RepeatUntilStep step = repeat_until_step(false, state, 3, 4);
        if (step == RepeatUntilStep::Run) {
            ticks_with_a_run.push_back(tick);
            state = RepeatUntilState{.runs = (state ? state->runs : 0U) + 1U, .ticks_since_run = 1};
        } else if (step == RepeatUntilStep::Wait) {
            state = RepeatUntilState{.runs = state ? state->runs : 0U,
                                     .ticks_since_run = (state ? state->ticks_since_run : 0U) + 1U};
        } else {
            ASSERT_EQ(step, RepeatUntilStep::GiveUp);
            gave_up_at = tick;
            break;
        }
    }
    EXPECT_EQ(ticks_with_a_run, (std::vector<int>{0, 4, 8}));
    EXPECT_EQ(gave_up_at, std::optional<int>(12));
}

TEST(ScriptConstructs, repeat_until_never_runs_the_action_once_the_condition_holds) {
    const RepeatUntilState waiting{.runs = 1, .ticks_since_run = 9};
    EXPECT_EQ(repeat_until_step(true, std::nullopt, 3, 4), RepeatUntilStep::Done);
    EXPECT_EQ(repeat_until_step(true, waiting, 3, 4), RepeatUntilStep::Done);
}

TEST(ScriptConstructs, a_keyword_is_a_whole_word) {
    EXPECT_EQ(keyword_rest("wait_until 5 quit", wait_until_keyword), std::optional<std::string_view>("5 quit"));
    EXPECT_EQ(keyword_rest("  wait_until", wait_until_keyword), std::optional<std::string_view>(""));
    EXPECT_FALSE(keyword_rest("wait_untilx 5", wait_until_keyword).has_value());
    EXPECT_FALSE(keyword_rest("wait 5", wait_until_keyword).has_value());
}

}  // namespace
}  // namespace retreat::engine_core
