// Ports of command_args.rs and command_error.rs tests, plus the golden error messages and parse results of
// migration/reference/values/command_errors.json (captured from the frozen Rust build).
#include "retreat_engine_api/command_args.hpp"

#include <gtest/gtest.h>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>

#include "retreat_engine_api/float_text.hpp"

namespace retreat::engine_api {
namespace {

CommandArgs wait_args(std::vector<std::string> values) {
    return {"wait", "wait <frames>", std::move(values)};
}

TEST(CommandArgs, parse_reads_typed_values) {
    const auto frames = wait_args({"12"}).parse<std::uint32_t>(0, "frames");
    if (!frames.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(*frames, 12U);
}

TEST(CommandArgs, parse_reports_the_bad_value_and_the_usage) {
    const auto error = wait_args({"soon"}).parse<std::uint32_t>(0, "frames");
    ASSERT_FALSE(error.has_value());
    EXPECT_EQ(error.error().code, CommandErrorCode::InvalidArgument);
    EXPECT_NE(error.error().message.find("<frames> = `soon` is invalid"), std::string::npos) << error.error().message;
    EXPECT_NE(error.error().message.find("usage: wait <frames>"), std::string::npos) << error.error().message;
}

TEST(CommandArgs, parse_of_a_missing_argument_is_a_count_error) {
    const auto error = wait_args({}).parse<std::uint32_t>(0, "frames");
    ASSERT_FALSE(error.has_value());
    EXPECT_EQ(error.error().code, CommandErrorCode::WrongArgumentCount);
    EXPECT_EQ(error.error().message, "`wait` takes 1 argument(s) but got 0; usage: wait <frames>");
}

TEST(CommandArgs, expect_count_accepts_the_right_count_only) {
    EXPECT_TRUE(wait_args({"1"}).expect_count(1).has_value());
    EXPECT_FALSE(wait_args({"1", "2"}).expect_count(1).has_value());
}

TEST(CommandArgs, rest_gives_the_arguments_from_an_index_and_nothing_past_the_end) {
    const CommandArgs args("net.send", "net.send <command line...>", {"physics.push", "a", "1"});
    ASSERT_EQ(args.rest(1).size(), 2U);
    EXPECT_EQ(args.rest(1)[0], "a");
    EXPECT_TRUE(args.rest(3).empty());
    EXPECT_TRUE(args.rest(99).empty());
}

TEST(CommandError, unknown_command_message_lists_known_ids) {
    const auto error = unknown_command_error("wiat", {"quit", "wait"});
    EXPECT_EQ(error.code, CommandErrorCode::UnknownCommand);
    EXPECT_NE(error.message.find("unknown command `wiat`"), std::string::npos) << error.message;
    EXPECT_NE(error.message.find("known commands: quit, wait"), std::string::npos) << error.message;
}

TEST(CommandError, wrong_argument_count_message_shows_usage) {
    EXPECT_EQ(wrong_argument_count_error("wait", "wait <frames>", 1, 0).message,
              "`wait` takes 1 argument(s) but got 0; usage: wait <frames>");
}

nlohmann::json load_golden() {
    std::ifstream file(RETREAT_COMMAND_ERRORS_GOLDEN);
    EXPECT_TRUE(file.good()) << "golden file missing: " << RETREAT_COMMAND_ERRORS_GOLDEN;
    return nlohmann::json::parse(file);
}

CommandArgs demo_args(const nlohmann::json& golden, std::vector<std::string> values) {
    return {golden["id"].get<std::string>(), golden["usage"].get<std::string>(), std::move(values)};
}

TEST(CommandErrorsGolden, count_failure_and_unknown_command_messages_match_the_rust_build) {
    const auto golden = load_golden();
    const auto& counts = golden["counts"];
    const CommandArgs one_value = demo_args(golden, {"x"});
    EXPECT_EQ(one_value.expect_count(0).error().message, counts["expect_count_0"].get<std::string>());
    EXPECT_EQ(one_value.expect_count(2).error().message, counts["expect_count_2"].get<std::string>());
    EXPECT_EQ(one_value.parse<std::string>(1, "b").error().message, counts["parse_missing_index_1"].get<std::string>());
    EXPECT_EQ(one_value.failure("no such thing; do X").message, counts["failure"].get<std::string>());
    EXPECT_EQ(unknown_command_error("nope.cmd", {"a.b", "c.d"}).message, counts["unknown_command"].get<std::string>());
}

// The golden's "ok <value>" text for a float, as the value it denotes.
template <class Float>
void expect_float_equals_golden(Float actual, const std::string& expected_text, const std::string& context) {
    if (expected_text == "NaN") {
        EXPECT_TRUE(std::isnan(actual)) << context;
    } else if (expected_text == "inf") {
        EXPECT_EQ(actual, std::numeric_limits<Float>::infinity()) << context;
    } else if (expected_text == "-inf") {
        EXPECT_EQ(actual, -std::numeric_limits<Float>::infinity()) << context;
    } else {
        double expected = 0;
        const auto parsed =
            std::from_chars(expected_text.data(), expected_text.data() + expected_text.size(), expected);
        ASSERT_EQ(parsed.ec, std::errc()) << context;
        EXPECT_EQ(actual, static_cast<Float>(expected)) << context;
        EXPECT_EQ(std::signbit(actual), std::signbit(expected)) << context << " (sign of zero)";
    }
}

template <class Integer>
void expect_integer_result(const CommandArgs& args, const std::string& result, const std::string& context) {
    const auto parsed = args.parse<Integer>(0, "a");
    if (result.starts_with("ok ")) {
        ASSERT_TRUE(parsed.has_value()) << context << ": " << parsed.error().message;
        EXPECT_EQ(std::to_string(*parsed), result.substr(3)) << context;
    } else {
        ASSERT_FALSE(parsed.has_value()) << context;
        EXPECT_EQ(parsed.error().message, result) << context;
    }
}

template <class Float>
void expect_float_result(const CommandArgs& args, const std::string& result, const std::string& context) {
    const auto parsed = args.parse<Float>(0, "a");
    if (result.starts_with("ok ")) {
        ASSERT_TRUE(parsed.has_value()) << context << ": " << parsed.error().message;
        expect_float_equals_golden<Float>(*parsed, result.substr(3), context);
    } else {
        ASSERT_FALSE(parsed.has_value()) << context;
        EXPECT_EQ(parsed.error().message, result) << context;
    }
}

TEST(CommandErrorsGolden, every_parse_case_gives_the_rust_value_or_the_rust_message) {
    const auto golden = load_golden();
    ASSERT_GE(golden["parse"].size(), 50U);
    for (const auto& entry : golden["parse"]) {
        const std::string type = entry["type"];
        const std::string value = entry["value"];
        const std::string result = entry["result"];
        std::string context = type;
        context += " `";
        context += value;
        context += "`";
        const CommandArgs args = demo_args(golden, {value});
        if (type == "f32") {
            expect_float_result<float>(args, result, context);
        } else if (type == "f64") {
            expect_float_result<double>(args, result, context);
        } else if (type == "u32") {
            expect_integer_result<std::uint32_t>(args, result, context);
        } else if (type == "u64" || type == "usize") {
            expect_integer_result<std::uint64_t>(args, result, context);
        } else if (type == "i32") {
            expect_integer_result<std::int32_t>(args, result, context);
        } else if (type == "i64") {
            expect_integer_result<std::int64_t>(args, result, context);
        } else if (type == "u8") {
            expect_integer_result<std::uint8_t>(args, result, context);
        } else if (type == "bool") {
            const auto parsed = args.parse<bool>(0, "a");
            if (result.starts_with("ok ")) {
                ASSERT_TRUE(parsed.has_value()) << context;
                EXPECT_EQ(*parsed ? "true" : "false", result.substr(3)) << context;
            } else {
                ASSERT_FALSE(parsed.has_value()) << context;
                EXPECT_EQ(parsed.error().message, result) << context;
            }
        } else {
            FAIL() << "golden type `" << type << "` has no C++ counterpart in this test";
        }
    }
}

TEST(CommandParse, integer_overflow_is_reported_before_a_later_bad_character_like_rust) {
    const CommandArgs args = wait_args({"99999999999x"});
    EXPECT_NE(args.parse<std::int32_t>(0, "frames").error().message.find("too large"), std::string::npos);
    EXPECT_NE(wait_args({"5x"}).parse<std::int32_t>(0, "frames").error().message.find("invalid digit"),
              std::string::npos);
}

TEST(CommandParse, the_extreme_values_of_each_signed_width_parse) {
    const auto smallest = wait_args({"-9223372036854775808"}).parse<std::int64_t>(0, "n");
    if (!smallest.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(*smallest, std::numeric_limits<std::int64_t>::min());
    const auto largest = wait_args({"127"}).parse<std::int8_t>(0, "n");
    if (!largest.has_value()) {
        FAIL() << "expected a value";
    }
    EXPECT_EQ(*largest, 127);
    EXPECT_FALSE(wait_args({"128"}).parse<std::int8_t>(0, "n").has_value());
    EXPECT_TRUE(wait_args({"-128"}).parse<std::int8_t>(0, "n").has_value());
}

}  // namespace
}  // namespace retreat::engine_api

namespace retreat::engine_api {
namespace {

TEST(CommandArgs, float_text_is_written_as_rust_writes_it) {
    EXPECT_EQ(float_text(0.0F), "0");
    EXPECT_EQ(float_text(-2.5F), "-2.5");
    EXPECT_EQ(float_text(0.001F), "0.001");
    EXPECT_EQ(float_text(std::numeric_limits<float>::quiet_NaN()), "NaN");
}

}  // namespace
}  // namespace retreat::engine_api
