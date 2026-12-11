// Ports of command_line.rs tests, plus the golden line splitting of migration/reference/values/command_errors.json.
#include "retreat_engine_api/command_line.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <nlohmann/json.hpp>

namespace retreat::engine_api {
namespace {

TEST(CommandLine, splits_id_and_arguments) {
    const auto parsed = parse_command_line("assert.position cube 0 0.5 0");
    if (!parsed.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(parsed->id, "assert.position");
    EXPECT_EQ(parsed->args, (std::vector<std::string>{"cube", "0", "0.5", "0"}));
}

TEST(CommandLine, a_command_without_arguments_has_empty_args) {
    const auto parsed = parse_command_line("quit");
    if (!parsed.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(parsed->id, "quit");
    EXPECT_TRUE(parsed->args.empty());
}

TEST(CommandLine, extra_whitespace_is_ignored) {
    const auto parsed = parse_command_line("   wait \t  3   ");
    if (!parsed.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(parsed->id, "wait");
    EXPECT_EQ(parsed->args, (std::vector<std::string>{"3"}));
}

TEST(CommandLine, blank_and_comment_lines_are_not_commands) {
    for (const char* line : {"", "   ", "# a comment", "   # indented comment"}) {
        EXPECT_FALSE(parse_command_line(line).has_value()) << line;
    }
}

TEST(CommandLine, unicode_white_space_separates_words_like_rust) {
    // U+00A0 (no-break space) and U+3000 are White_Space; the line is UTF-8.
    const auto parsed = parse_command_line("a.b\xC2\xA0x\xE3\x80\x80y");
    if (!parsed.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(parsed->id, "a.b");
    EXPECT_EQ(parsed->args, (std::vector<std::string>{"x", "y"}));
    EXPECT_FALSE(parse_command_line("\xC2\xA0# hidden comment").has_value());
}

TEST(CommandLine, matches_the_frozen_rust_build_on_every_reference_line) {
    std::ifstream file(RETREAT_COMMAND_ERRORS_GOLDEN);
    ASSERT_TRUE(file.good()) << "golden file missing: " << RETREAT_COMMAND_ERRORS_GOLDEN;
    const auto golden = nlohmann::json::parse(file);
    ASSERT_FALSE(golden["lines"].empty());
    for (const auto& entry : golden["lines"]) {
        const std::string line = entry["line"];
        const auto parsed = parse_command_line(line);
        if (entry["parsed"].is_null()) {
            EXPECT_FALSE(parsed.has_value()) << "line: " << line;
            continue;
        }
        if (!parsed.has_value()) {
            FAIL() << "line: " << line;
        }
        EXPECT_EQ(parsed->id, entry["parsed"]["id"].get<std::string>());
        EXPECT_EQ(parsed->args, entry["parsed"]["args"].get<std::vector<std::string>>()) << "line: " << line;
    }
}

}  // namespace
}  // namespace retreat::engine_api
