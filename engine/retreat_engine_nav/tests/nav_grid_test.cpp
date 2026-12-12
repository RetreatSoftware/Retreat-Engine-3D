// Port of the tests of `navigation.rs` (Rust names in the comments) and the golden file
// migration/reference/values/nav_grid.json captured from the frozen Rust build.
#include "retreat_engine_nav/nav_grid.hpp"

#include <gtest/gtest.h>

#include <bit>
#include <cstdint>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace retreat::engine_nav {
namespace {

NavGridSettings test_settings() {
    NavGridSettings settings;
    settings.min = Vec2(0.0F, 0.0F);
    settings.max = Vec2(20.0F, 10.0F);
    settings.cell = 0.5F;
    settings.floor_y = 0.0F;
    settings.agent_radius = 0.4F;
    settings.agent_height = 1.6F;
    settings.step_height = 0.3F;
    return settings;
}

// A wall across the middle (x 9..11) with a gap near z 9..10.
std::vector<NavBox> wall() {
    return {NavBox(Vec3(9.0F, 0.0F, 0.0F), Vec3(11.0F, 3.0F, 8.0F))};
}

NavGrid make_grid(const NavGridSettings& settings, const std::vector<NavBox>& boxes) {
    auto grid = NavGrid::from_boxes(settings, boxes);
    EXPECT_TRUE(grid.has_value()) << (grid ? "" : grid.error().message);
    return *grid;
}

// Rust `a_path_goes_around_a_wall_and_stays_clear_of_it`
TEST(NavGrid, a_path_goes_around_a_wall_and_stays_clear_of_it) {
    const NavGrid grid = make_grid(test_settings(), wall());
    const Vec3 from(2.0F, 0.0F, 2.0F);
    const Vec3 to(18.0F, 0.0F, 2.0F);
    const auto found = grid.find_path(from, to);
    if (!found.has_value()) {
        FAIL() << "a way through the gap";
    }
    const std::vector<Vec3>& path = found.value();
    EXPECT_EQ(path.back(), to);
    Vec3 at = from;
    bool through_gap = false;
    for (const Vec3& point : path) {
        EXPECT_TRUE(grid.line_is_clear(at, point))
            << "leg " << at.x << "," << at.z << " -> " << point.x << "," << point.z;
        through_gap = through_gap || point.z > 8.0F;
        at = point;
    }
    EXPECT_TRUE(through_gap);
    EXPECT_LE(path.size(), 4U) << "shortened to a few legs";
    EXPECT_GT(path_length(from, path), 16.0F);
}

// Rust `low_boxes_are_walked_over_and_high_ones_under`
TEST(NavGrid, low_boxes_are_walked_over_and_high_ones_under) {
    const std::vector<NavBox> boxes = {NavBox(Vec3(4.0F, 0.0F, 0.0F), Vec3(5.0F, 0.2F, 10.0F)),
                                       NavBox(Vec3(6.0F, 2.0F, 0.0F), Vec3(7.0F, 3.0F, 10.0F))};
    const NavGrid grid = make_grid(test_settings(), boxes);
    const auto found = grid.find_path(Vec3(1.0F, 0.0F, 5.0F), Vec3(18.0F, 0.0F, 5.0F));
    if (!found.has_value()) {
        FAIL() << "no path";
    }
    EXPECT_EQ(found.value().size(), 1U) << "one straight leg";
}

// Rust `no_path_when_closed_off_or_outside`
TEST(NavGrid, no_path_when_closed_off_or_outside) {
    const NavGrid grid = make_grid(test_settings(), {NavBox(Vec3(9.0F, 0.0F, -1.0F), Vec3(11.0F, 3.0F, 11.0F))});
    EXPECT_EQ(grid.find_path(Vec3(2.0F, 0.0F, 2.0F), Vec3(18.0F, 0.0F, 2.0F)), std::nullopt);
    EXPECT_EQ(grid.find_path(Vec3(-5.0F, 0.0F, 2.0F), Vec3(2.0F, 0.0F, 2.0F)), std::nullopt);
    EXPECT_EQ(grid.find_path(Vec3(2.0F, 0.0F, 2.0F), Vec3(10.0F, 0.0F, 5.0F)), std::nullopt)
        << "the goal is inside the wall";
}

// Rust `the_same_question_gets_the_same_path`
TEST(NavGrid, the_same_question_gets_the_same_path) {
    const NavGrid grid = make_grid(test_settings(), wall());
    const auto ask = [&grid] { return grid.find_path(Vec3(2.0F, 0.0F, 5.0F), Vec3(18.0F, 0.0F, 5.0F)); };
    EXPECT_EQ(ask(), ask());
}

// Rust `bad_settings_are_named`
TEST(NavGrid, bad_settings_are_named) {
    NavGridSettings bad = test_settings();
    bad.cell = 0.0F;
    auto result = validate_nav_settings(bad);
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().message.find("cell"), std::string::npos);
    bad = test_settings();
    bad.max = Vec2(-1.0F, 5.0F);
    result = validate_nav_settings(bad);
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().message.find("min"), std::string::npos);
    // Rust panicked in `from_boxes`; here the caller gets the same text as an error.
    const auto grid = NavGrid::from_boxes(bad, {});
    ASSERT_FALSE(grid.has_value());
    EXPECT_EQ(grid.error(), result.error());
}

TEST(NavGrid, start_and_goal_in_one_cell_is_one_point_at_the_goal_on_the_floor) {
    NavGridSettings settings = test_settings();
    settings.floor_y = 1.0F;
    const NavGrid grid = make_grid(settings, {});
    const auto path = grid.find_path(Vec3(2.1F, 5.0F, 2.1F), Vec3(2.2F, 9.0F, 2.2F));
    if (!path.has_value()) {
        FAIL() << "no path";
    }
    const std::vector<Vec3>& points = path.value();
    ASSERT_EQ(points.size(), 1U);
    EXPECT_EQ(points.front(), Vec3(2.2F, 1.0F, 2.2F));
}

TEST(NavGrid, a_box_blocks_cells_within_the_agent_radius_only) {
    const NavGrid grid = make_grid(test_settings(), {NavBox(Vec3(5.0F, 0.0F, 5.0F), Vec3(6.0F, 2.0F, 6.0F))});
    // Box x 5..6 grown by 0.4 is 4.6..6.4: cells 9 (4.5..5.0) to 12 (6.0..6.5) are blocked, 8 and 13 are not.
    EXPECT_FALSE(grid.is_walkable(UVec2(9, 10)));
    EXPECT_FALSE(grid.is_walkable(UVec2(12, 10)));
    EXPECT_TRUE(grid.is_walkable(UVec2(8, 10)));
    EXPECT_TRUE(grid.is_walkable(UVec2(13, 10)));
    EXPECT_FALSE(grid.is_walkable(UVec2(1000, 0))) << "outside the grid is never walkable";
}

TEST(NavGrid, a_box_touching_a_cell_edge_only_does_not_block_it) {
    NavGridSettings settings = test_settings();
    settings.agent_radius = 0.0F;
    const NavGrid grid = make_grid(settings, {NavBox(Vec3(5.0F, 0.0F, 5.0F), Vec3(6.0F, 2.0F, 6.0F))});
    EXPECT_TRUE(grid.is_walkable(UVec2(9, 10)));
    EXPECT_FALSE(grid.is_walkable(UVec2(10, 10)));
    EXPECT_FALSE(grid.is_walkable(UVec2(11, 11)));
    EXPECT_TRUE(grid.is_walkable(UVec2(12, 10)));
}

TEST(NavGrid, boxes_far_outside_the_grid_block_nothing) {
    const NavGrid grid = make_grid(test_settings(), {NavBox(Vec3(-100.0F, 0.0F, -100.0F), Vec3(-90.0F, 2.0F, 90.0F)),
                                                     NavBox(Vec3(1.0e9F, 0.0F, 0.0F), Vec3(2.0e9F, 2.0F, 5.0F))});
    for (std::uint32_t row = 0; row < grid.rows(); ++row) {
        for (std::uint32_t column = 0; column < grid.columns(); ++column) {
            ASSERT_TRUE(grid.is_walkable(UVec2(column, row)));
        }
    }
}

TEST(NavGrid, cell_of_and_center_agree) {
    const NavGrid grid = make_grid(test_settings(), {});
    EXPECT_EQ(grid.columns(), 40U);
    EXPECT_EQ(grid.rows(), 20U);
    EXPECT_EQ(grid.cell_of(Vec3(0.74F, 7.0F, 0.26F)), UVec2(1, 0));
    EXPECT_EQ(grid.cell_of(Vec3(-0.01F, 0.0F, 1.0F)), std::nullopt);
    EXPECT_EQ(grid.cell_of(Vec3(20.0F, 0.0F, 1.0F)), std::nullopt);
    EXPECT_EQ(grid.center(UVec2(1, 0)), Vec3(0.75F, 0.0F, 0.25F));
}

// ---- the golden file ----

std::uint32_t bits(float value) {
    return std::bit_cast<std::uint32_t>(value);
}

Vec3 to_vec3(const nlohmann::json& value) {
    return {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
}

TEST(NavGridGolden, every_reference_grid_path_and_error_matches_the_rust_build_bit_for_bit) {
    std::ifstream file(RETREAT_NAV_GRID_GOLDEN);
    ASSERT_TRUE(file.good()) << "golden file missing: " << RETREAT_NAV_GRID_GOLDEN;
    const auto golden = nlohmann::json::parse(file);
    ASSERT_EQ(golden["grids"].size(), 13U);
    std::size_t paths_found = 0;
    std::size_t paths_missing = 0;
    for (const auto& entry : golden["grids"]) {
        const std::string name = entry["name"];
        const auto& json_settings = entry["settings"];
        NavGridSettings settings;
        settings.min = Vec2(json_settings["min"][0].get<float>(), json_settings["min"][1].get<float>());
        settings.max = Vec2(json_settings["max"][0].get<float>(), json_settings["max"][1].get<float>());
        settings.cell = json_settings["cell"].get<float>();
        settings.floor_y = json_settings["floor_y"].get<float>();
        settings.agent_radius = json_settings["agent_radius"].get<float>();
        settings.agent_height = json_settings["agent_height"].get<float>();
        settings.step_height = json_settings["step_height"].get<float>();
        std::vector<NavBox> boxes;
        for (const auto& box : entry["boxes"]) {
            boxes.emplace_back(to_vec3(box[0]), to_vec3(box[1]));
        }
        const NavGrid grid = make_grid(settings, boxes);
        ASSERT_EQ(grid.columns(), entry["columns"].get<std::uint32_t>()) << name;
        ASSERT_EQ(grid.rows(), entry["rows"].get<std::uint32_t>()) << name;
        const auto& walkable_rows = entry["walkable_rows"];
        for (std::uint32_t row = 0; row < grid.rows(); ++row) {
            std::string actual;
            for (std::uint32_t column = 0; column < grid.columns(); ++column) {
                actual += grid.is_walkable(UVec2(column, row)) ? '.' : '#';
            }
            ASSERT_EQ(actual, walkable_rows[row].get<std::string>()) << name << " row " << row;
        }
        std::size_t index = 0;
        for (const auto& reference : entry["paths"]) {
            const Vec3 from = to_vec3(reference["from"]);
            const Vec3 to = to_vec3(reference["to"]);
            const std::string label = name + " path " + std::to_string(index++);
            EXPECT_EQ(grid.line_is_clear(from, to), reference["line_is_clear"].get<bool>()) << label;
            const auto actual = grid.find_path(from, to);
            if (reference["path"].is_null()) {
                EXPECT_FALSE(actual.has_value()) << label;
                EXPECT_TRUE(reference["length"].is_null()) << label;
                ++paths_missing;
                continue;
            }
            ASSERT_TRUE(actual.has_value()) << label;
            ++paths_found;
            ASSERT_EQ(actual->size(), reference["path"].size()) << label;
            for (std::size_t point = 0; point < actual->size(); ++point) {
                const Vec3 expected = to_vec3(reference["path"][point]);
                const Vec3& got = (*actual)[point];
                EXPECT_TRUE(bits(got.x) == bits(expected.x) && bits(got.y) == bits(expected.y) &&
                            bits(got.z) == bits(expected.z))
                    << label << " point " << point << ": got " << got.x << "," << got.y << "," << got.z << " expected "
                    << expected.x << "," << expected.y << "," << expected.z;
            }
            EXPECT_EQ(bits(path_length(from, *actual)), bits(reference["length"].get<float>())) << label;
        }
    }
    // The file must hold both kinds of answer, or this test proves little.
    EXPECT_GT(paths_found, 200U);
    EXPECT_GT(paths_missing, 100U);

    const auto& errors = golden["settings_errors"];
    ASSERT_EQ(errors.size(), 7U);
    const NavGridSettings base = test_settings();
    std::vector<NavGridSettings> bad(7, base);
    bad[0].max = Vec2(0.0F, 0.0F);
    bad[1].cell = 0.0F;
    bad[2].agent_height = -1.0F;
    bad[3].agent_radius = -0.5F;
    bad[4].step_height = std::numeric_limits<float>::quiet_NaN();
    bad[5].floor_y = std::numeric_limits<float>::infinity();
    bad[6].cell = 0.01F;
    for (std::size_t index = 0; index < bad.size(); ++index) {
        const auto result = validate_nav_settings(bad[index]);
        ASSERT_FALSE(result.has_value()) << errors[index][0];
        EXPECT_EQ(result.error().message, errors[index][1].get<std::string>()) << errors[index][0];
    }
}

}  // namespace
}  // namespace retreat::engine_nav
