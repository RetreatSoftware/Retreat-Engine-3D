// The engine API version (version.hpp): its form is read textually by Retreat-Forge. It started at 0.1.0, the Rust
// version the resolver plans of migration/reference/modules.json were made with; 0.1.1 added scene_look.hpp.
#include "retreat_engine_api/version.hpp"

#include <gtest/gtest.h>

#include <cctype>
#include <string>
#include <string_view>

namespace {

using retreat::engine_api::engine_api_version_text;

TEST(EngineApiVersion, is_the_version_the_file_says) {
    EXPECT_EQ(engine_api_version_text, "0.1.1");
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
