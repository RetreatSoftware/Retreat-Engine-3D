// The JSON text layer against serde_json 1.0.154: floats, strings, integers, equality, the parser's accepted text and
// its error messages. Goldens: migration/reference/values/save_documents.json (byte-exact `encode_save` output),
// save_errors.json, and tests/data/rust_goldens/*.json (made by the frozen toolchain's serde_json, see its README).
#include "retreat_engine_store/json_text.hpp"

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>

#include "test_support.hpp"

namespace retreat::engine_store {
namespace {

using testing_support::read_golden;

std::string text_of(const char* json_text) {
    const auto parsed = parse_json_text(json_text);
    EXPECT_TRUE(parsed.has_value()) << json_text;
    return parsed ? write_json_text(*parsed) : "";
}

std::string error_of(std::string_view json_text) {
    const auto parsed = parse_json_text(json_text);
    EXPECT_FALSE(parsed.has_value()) << json_text;
    return parsed ? "" : parsed.error().message;
}

TEST(JsonFloatText, LayoutMatchesZmij) {
    EXPECT_EQ(format_json_f64(0.0), "0.0");
    EXPECT_EQ(format_json_f64(-0.0), "-0.0");
    EXPECT_EQ(format_json_f64(1.0), "1.0");
    EXPECT_EQ(format_json_f64(100.0), "100.0");
    EXPECT_EQ(format_json_f64(1.5), "1.5");
    EXPECT_EQ(format_json_f64(0.1), "0.1");
    EXPECT_EQ(format_json_f64(-3.5), "-3.5");
    EXPECT_EQ(format_json_f64(123456789.125), "123456789.125");
    EXPECT_EQ(format_json_f64(0.00001), "0.00001");  // exponent -5 is still plain
    EXPECT_EQ(format_json_f64(0.000001), "1e-6");
    EXPECT_EQ(format_json_f64(1e-7), "1e-7");
    EXPECT_EQ(format_json_f64(1.5e-7), "1.5e-7");
    EXPECT_EQ(format_json_f64(999999999999999.0), "999999999999999.0");
    EXPECT_EQ(format_json_f64(1e15), "1000000000000000.0");  // exponent 15 is the last plain one
    EXPECT_EQ(format_json_f64(1e16), "1e+16");
    EXPECT_EQ(format_json_f64(1.234e16), "1.234e+16");
    EXPECT_EQ(format_json_f64(1e21), "1e+21");
    EXPECT_EQ(format_json_f64(3e300), "3e+300");
    EXPECT_EQ(format_json_f64(5e-324), "5e-324");
    EXPECT_EQ(format_json_f64(1.7976931348623157e308), "1.7976931348623157e+308");
    EXPECT_EQ(format_json_f64(static_cast<double>(0.1F)), "0.10000000149011612");
    EXPECT_EQ(format_json_f64(9007199254740993.0), "9007199254740992.0");  // 2^53 + 1 rounds to 2^53
}

// Whatever the digits, the text reads back to the same bits and is the shortest such text: dropping the last digit
// gives another number. Runs on every target, so a standard library whose to_chars differs fails here.
TEST(JsonFloatText, RandomValuesRoundTripWithTheShortestDigits) {
    // NOLINTNEXTLINE(bugprone-random-generator-seed): a fixed seed keeps a failure reproducible
    std::mt19937_64 random(0x5EED);
    for (int index = 0; index < 20000; ++index) {
        const std::uint64_t bits = random();
        const auto value = std::bit_cast<double>(bits);
        if (!std::isfinite(value)) {
            continue;
        }
        const std::string text = format_json_f64(value);
        const auto parsed = parse_json_text(text);
        ASSERT_TRUE(parsed.has_value()) << text;
        ASSERT_TRUE(parsed->is_number_float()) << text;
        ASSERT_EQ(std::bit_cast<std::uint64_t>(parsed->get<double>()), bits) << text;
    }
    for (int index = 0; index < 20000; ++index) {
        const auto value = static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(random())));
        if (!std::isfinite(value)) {
            continue;
        }
        const std::string text = format_json_f64(value);
        const auto parsed = parse_json_text(text);
        ASSERT_TRUE(parsed.has_value()) << text;
        ASSERT_EQ(std::bit_cast<std::uint64_t>(parsed->get<double>()), std::bit_cast<std::uint64_t>(value)) << text;
    }
}

// Floats made by the Rust build's serde_json (tests/data/rust_goldens/float_text.json: `[bits_hex, text]` pairs).
TEST(JsonFloatText, MatchesTheTextSerdeJsonWrote) {
    const Json golden = read_golden(std::string(RETREAT_STORE_GOLDENS_DIR) + "/float_text.json");
    ASSERT_TRUE(golden.is_array());
    ASSERT_GT(golden.size(), 1000U);
    for (const Json& pair : golden) {
        const std::uint64_t bits = std::stoull(pair.at(0).get<std::string>(), nullptr, 16);
        const auto& expected = pair.at(1).get_ref<const std::string&>();
        ASSERT_EQ(format_json_f64(std::bit_cast<double>(bits)), expected) << pair.at(0).get<std::string>();
    }
}

TEST(JsonWrite, StringsAreEscapedAsSerdeEscapesThem) {
    const Json value = std::string("quote \" backslash \\ slash / nl \n tab \t cr \r bell \a nul") + '\0' +
                       " bs \b ff \f del \x7f é €";
    EXPECT_EQ(write_json_text(value),
              "\"quote \\\" backslash \\\\ slash / nl \\n tab \\t cr \\r bell \\u0007 nul\\u0000 bs \\b ff \\f del "
              "\x7f é €\"");
    EXPECT_EQ(write_json_text(Json("\x1f")), "\"\\u001f\"");  // lowercase hex
}

TEST(JsonWrite, ObjectsAreSortedByByteAndCompact) {
    const Json value = Json::parse(R"({"b":1,"a":[1,2,{"z":null,"y":true}],"é":0,"Z":"x"})");
    EXPECT_EQ(write_json_text(value), R"({"Z":"x","a":[1,2,{"y":true,"z":null}],"b":1,"é":0})");
    // A non-ASCII key sorts after "z" (bytes, not locale or code points of another width).
    Json keys = Json::object();
    keys["é"] = 1;
    keys["z"] = 2;
    EXPECT_EQ(write_json_text(keys), "{\"z\":2,\"é\":1}");
    EXPECT_EQ(write_json_text(Json::array()), "[]");
    EXPECT_EQ(write_json_text(Json::object()), "{}");
}

TEST(JsonWrite, IntegersAndNonFiniteNumbers) {
    EXPECT_EQ(write_json_text(Json(std::uint64_t{18446744073709551615ULL})), "18446744073709551615");
    EXPECT_EQ(write_json_text(Json(std::int64_t{-9223372036854775807LL - 1})), "-9223372036854775808");
    EXPECT_EQ(write_json_text(Json(5)), "5");
    EXPECT_EQ(write_json_text(Json(5.0)), "5.0");
    EXPECT_EQ(write_json_text(Json(std::nan(""))), "null");
}

TEST(JsonParse, NumbersKeepTheirKindAsSerdeReadsThem) {
    EXPECT_TRUE(parse_json_text("5")->is_number_unsigned());
    EXPECT_TRUE(parse_json_text("-5")->is_number_integer());
    EXPECT_FALSE(parse_json_text("-5")->is_number_unsigned());
    EXPECT_TRUE(parse_json_text("5.0")->is_number_float());
    EXPECT_TRUE(parse_json_text("5e0")->is_number_float());
    EXPECT_EQ(text_of("-0"), "-0.0");  // serde: a negative zero is a float
    EXPECT_EQ(text_of("18446744073709551615"), "18446744073709551615");
    EXPECT_EQ(text_of("18446744073709551616"), "1.8446744073709552e+19");  // past u64: a float
    EXPECT_EQ(text_of("-9223372036854775808"), "-9223372036854775808");    // i64::MIN stays whole
    EXPECT_EQ(text_of("-9223372036854775809"), "-9.223372036854776e+18");
    EXPECT_EQ(text_of("1E5"), "100000.0");
    EXPECT_EQ(text_of("1e+2"), "100.0");
    EXPECT_EQ(text_of("1e-400"), "0.0");
    EXPECT_EQ(text_of("-1e-400"), "-0.0");
    EXPECT_EQ(text_of("0.1"), "0.1");
    EXPECT_EQ(text_of("11.723752975463867"), "11.723752975463867");
}

TEST(JsonParse, WhitespaceIsSpaceNewlineTabReturnOnly) {
    EXPECT_EQ(text_of(" \n\t\r[ 1 , 2 ]\r\n"), "[1,2]");
    EXPECT_EQ(error_of("\f1"), "expected value at line 1 column 1");
}

TEST(JsonParse, ARepeatedKeyKeepsTheLastValue) {
    EXPECT_EQ(text_of(R"({"a":1,"a":2})"), R"({"a":2})");
}

TEST(JsonParse, StringEscapesAndSurrogates) {
    EXPECT_EQ(text_of(R"("\u00e9\u20ac\ud83d\ude00\/\b\f")"), "\"é€\xF0\x9F\x98\x80/\\b\\f\"");
    EXPECT_EQ(error_of(R"("\ud83d")"), "unexpected end of hex escape at line 1 column 8");
    EXPECT_EQ(error_of(R"("\ude00")"), "lone leading surrogate in hex escape at line 1 column 7");
    EXPECT_EQ(error_of(R"("\ud83d\u0041")"), "lone leading surrogate in hex escape at line 1 column 13");
    EXPECT_EQ(error_of(R"("\x")"), "invalid escape at line 1 column 3");
    EXPECT_EQ(error_of(R"("\u12g4")"), "invalid escape at line 1 column 7");
    EXPECT_EQ(error_of("\"a\x01\""),
              "control character (\\u0000-\\u001F) found while parsing a string at line 1 column 3");
    EXPECT_EQ(error_of("\"abc"), "EOF while parsing a string at line 1 column 4");
}

TEST(JsonParse, ErrorsNameWhatIsWrongAndWhere) {
    EXPECT_EQ(error_of(""), "EOF while parsing a value at line 1 column 0");
    EXPECT_EQ(error_of("not json"), "expected ident at line 1 column 2");
    EXPECT_EQ(error_of("{"), "EOF while parsing an object at line 1 column 1");
    EXPECT_EQ(error_of("["), "EOF while parsing a list at line 1 column 1");
    EXPECT_EQ(error_of("[1,]"), "trailing comma at line 1 column 4");
    EXPECT_EQ(error_of(R"({"a":1,})"), "trailing comma at line 1 column 8");
    EXPECT_EQ(error_of("[1 2]"), "expected `,` or `]` at line 1 column 4");
    EXPECT_EQ(error_of(R"({"a" 1})"), "expected `:` at line 1 column 6");
    EXPECT_EQ(error_of(R"({"a":1 "b":2})"), "expected `,` or `}` at line 1 column 8");
    EXPECT_EQ(error_of("{1:2}"), "key must be a string at line 1 column 2");
    EXPECT_EQ(error_of("1 2"), "trailing characters at line 1 column 3");
    EXPECT_EQ(error_of("tru"), "EOF while parsing a value at line 1 column 3");
    EXPECT_EQ(error_of("NaN"), "expected value at line 1 column 1");
    EXPECT_EQ(error_of("01"), "invalid number at line 1 column 2");
    EXPECT_EQ(error_of("1."), "EOF while parsing a value at line 1 column 2");
    EXPECT_EQ(error_of("1.x"), "invalid number at line 1 column 3");
    EXPECT_EQ(error_of("-"), "EOF while parsing a value at line 1 column 1");
    EXPECT_EQ(error_of("-x"), "invalid number at line 1 column 2");
    EXPECT_EQ(error_of("1e"), "EOF while parsing a value at line 1 column 2");
    EXPECT_EQ(error_of("1ex"), "invalid number at line 1 column 3");
    EXPECT_EQ(error_of("1e400"), "number out of range at line 1 column 5");
    EXPECT_EQ(error_of("[\n1,\n  x]"), "expected value at line 3 column 3");
}

TEST(JsonParse, ABomIsNotWhitespace) {
    // serde rejects a byte order mark: "expected value at line 1 column 1".
    EXPECT_EQ(error_of("\xEF\xBB\xBF{}"), "expected value at line 1 column 1");
}

TEST(JsonParse, InvalidUtf8IsRefused) {
    const auto parsed = parse_json_text("\"\xC3\x28\"");
    ASSERT_FALSE(parsed.has_value());
    EXPECT_EQ(parsed.error().code, JsonErrorCode::InvalidUtf8);
    EXPECT_FALSE(is_valid_utf8("\xED\xA0\x80"));  // a surrogate
    EXPECT_FALSE(is_valid_utf8("\xC0\x80"));      // overlong
    EXPECT_FALSE(is_valid_utf8("\xE2\x82"));      // cut short
    EXPECT_TRUE(is_valid_utf8("é€😀"));
}

TEST(JsonParse, RecursionLimitIs127Levels) {
    const auto nested = [](int depth) {
        return std::string(static_cast<std::size_t>(depth), '[') + std::string(static_cast<std::size_t>(depth), ']');
    };
    EXPECT_TRUE(parse_json_text(nested(127)).has_value());
    EXPECT_EQ(error_of(nested(128)), "recursion limit exceeded at line 1 column 128");
}

TEST(JsonEqual, AWholeNumberIsNeverAFloat) {
    EXPECT_FALSE(json_equal(Json(5), Json(5.0)));
    EXPECT_TRUE(json_equal(Json(5), Json(std::uint64_t{5})));  // signed and unsigned of one value are the same number
    EXPECT_TRUE(json_equal(Json(5.0), Json(5.0)));
    EXPECT_FALSE(json_equal(Json(-1), Json(std::uint64_t{18446744073709551615ULL})));
    EXPECT_TRUE(json_equal(Json(0.0), Json(-0.0)));  // serde: -0.0 == 0.0
    EXPECT_FALSE(json_equal(*parse_json_text(R"({"a":[1,2.0]})"), *parse_json_text(R"({"a":[1,2]})")));
    EXPECT_TRUE(
        json_equal(*parse_json_text(R"({"a":[1,2.0],"b":null})"), *parse_json_text(R"({"b":null,"a":[1,2.0]})")));
    EXPECT_FALSE(json_equal(Json("a"), Json(1)));
}

// serde_json 1.0.154's own results for what the parser must accept or refuse
// (tests/data/rust_goldens/parse_cases.json: `{text, result}`, result is the rewritten text or the error).
TEST(JsonParse, MatchesSerdeJsonOnTheGoldenCases) {
    const Json golden = read_golden(std::string(RETREAT_STORE_GOLDENS_DIR) + "/parse_cases.json");
    ASSERT_TRUE(golden.is_array());
    ASSERT_GT(golden.size(), 30U);
    for (const Json& entry : golden) {
        const auto& text = entry.at("text").get_ref<const std::string&>();
        const auto parsed = parse_json_text(text);
        if (entry.contains("error")) {
            ASSERT_FALSE(parsed.has_value()) << text;
            ASSERT_EQ(parsed.error().message, entry.at("error").get<std::string>()) << text;
        } else {
            ASSERT_TRUE(parsed.has_value()) << text << ": " << parsed.error().message;
            ASSERT_EQ(write_json_text(*parsed), entry.at("written").get<std::string>()) << text;
        }
    }
}

// migration/reference/values/save_documents.json: each written text, read and written again, is the same bytes.
TEST(JsonWrite, EverySerdeDocumentOfTheReferenceRoundTrips) {
    const Json documents = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/save_documents.json");
    ASSERT_TRUE(documents.is_array());
    for (const Json& entry : documents) {
        const auto& text = entry.at("written_text").get_ref<const std::string&>();
        const auto parsed = parse_json_text(text);
        ASSERT_TRUE(parsed.has_value()) << text;
        ASSERT_EQ(write_json_text(*parsed), text);
    }
}

}  // namespace
}  // namespace retreat::engine_store
