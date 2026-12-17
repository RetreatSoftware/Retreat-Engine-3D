// `--bots` (port of `platform/native_bots.rs`): the script per bot, the exit code and the stop on the first failure.
// Against a real server: the `bots` scenario of scripts/verify/cpp_net_game.mjs.
#include "bots.hpp"

#include <gtest/gtest.h>

namespace retreat::engine_platform {
namespace {

int run(std::uint32_t count, std::uint32_t first, const std::string& script) {
    // No --connect: the bots' own apps, without a network, so only the runner is under test.
    engine_core::LaunchOptions options;
    options.commands_file = "bot.cmds";
    options.headless = true;
    options.no_render = true;
    options.real_time = true;
    options.bots = engine_core::BotsLaunch{.count = count, .first = first};
    return run_bots(options, ScriptSource{.name = "bot.cmds", .text = script}, nullptr, nullptr);
}

TEST(Bots, every_placeholder_becomes_the_bot_number) {
    EXPECT_EQ(bot_script_text("account.login Bot{bot}\nchat.say hi from {bot}\n", 7),
              "account.login Bot7\nchat.say hi from 7\n");
    EXPECT_EQ(bot_script_text("quit\n", 3), "quit\n");
}

TEST(Bots, all_passing_exits_zero_and_says_so) {
    testing::internal::CaptureStdout();
    const int code = run(3, 5, "wait {bot}\nquit\n");
    const std::string out = testing::internal::GetCapturedStdout();
    EXPECT_EQ(code, 0);
    EXPECT_NE(out.find("retreat-bots: starting 3 bots (numbers 5 to 7), script `bot.cmds`"), std::string::npos) << out;
    EXPECT_NE(out.find("retreat-bots: 3 of 3 bots passed"), std::string::npos) << out;
}

TEST(Bots, one_failing_bot_stops_the_others_and_names_its_line) {
    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    // Bot 1 fails at once (`assert.entity_exists 1`); bot 2 would wait for a minute.
    const int code = run(2, 1, "wait_until 1 assert.entity_exists x{bot}\nwait 100000\nquit\n");
    const std::string out = testing::internal::GetCapturedStdout();
    const std::string errors = testing::internal::GetCapturedStderr();
    EXPECT_EQ(code, 1);
    EXPECT_NE(out.find("retreat-bots: 0 of 2 bots passed"), std::string::npos) << out;
    EXPECT_NE(errors.find("bot.cmds#bot1:1"), std::string::npos) << errors;
}

}  // namespace
}  // namespace retreat::engine_platform
