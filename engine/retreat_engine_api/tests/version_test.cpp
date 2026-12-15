// The engine API version (version.hpp): its form is read textually by Retreat-Forge, and it equals the version the
// Rust resolver plans of migration/reference/modules.json were made with (the Rust workspace version, 0.1.0).
#include "retreat_engine_api/version.hpp"

#include <gtest/gtest.h>

#include <cctype>
#include <string>
#include <string_view>

namespace {

using retreat::engine_api::engine_api_version_text;

TEST(EngineApiVersion, is_the_version_the_rust_resolver_plans_used) {
    EXPECT_EQ(engine_api_version_text, "0.1.0");
}

TEST(EngineApiVersion, is_three_numbers_separated_by_dots) {
    const std::string text(engine_api_version_text);
    int dots = 0;
    for (const char character : text) {
        if (character == '.') {
            ++dots;
        } else {
            EXPECT_TRUE(std::isdigit(static_cast<unsigned char>(character)) != 0) << text;
        }
    }
    EXPECT_EQ(dots, 2) << text;
}

}  // namespace
