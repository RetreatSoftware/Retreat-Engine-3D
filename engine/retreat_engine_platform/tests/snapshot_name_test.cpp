#include <gtest/gtest.h>

#include <string>

#include "retreat_engine_platform/snapshot.hpp"

namespace retreat::engine_platform {
namespace {

// Ported from the Rust `valid_name_maps_into_the_snapshot_directory` / invalid-name tests.
TEST(SnapshotName, a_valid_name_maps_into_the_snapshot_directory) {
    const auto file = snapshot_file_name("start_1-a");
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(*file, std::string(snapshot_directory) + "/start_1-a.png");
}

TEST(SnapshotName, a_name_that_could_leave_the_folder_is_refused_with_the_rule) {
    for (const std::string name : {"", "../x", "a/b", "a\\b", "a.b", "a b", "ü"}) {
        const auto file = snapshot_file_name(name);
        ASSERT_FALSE(file.has_value()) << name;
        EXPECT_NE(file.error().find("letters, digits, `_` and `-`"), std::string::npos) << file.error();
    }
}

}  // namespace
}  // namespace retreat::engine_platform
