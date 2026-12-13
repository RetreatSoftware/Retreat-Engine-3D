// `nav_boxes_from_world` against the golden file: the reference boxes spawned as fixed bodies give the grids and
// paths the frozen Rust build found. (Rust has no unit test of its own for it.)
#include "retreat_engine_nav/nav_boxes.hpp"

#include <gtest/gtest.h>

#include <bit>
#include <cstdint>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/transform.hpp"

namespace retreat::engine_nav {
namespace {

using engine_api::Entity;
using engine_api::PhysicsBody;
using engine_api::PhysicsBodyKind;
using engine_api::PhysicsShape;
using engine_api::Transform;
using engine_api::World;

Entity spawn_body(World& world, const std::string& name, const PhysicsBody& body, const Transform& transform) {
    const auto entity = world.spawn_named(name);
    EXPECT_TRUE(entity.has_value());
    world.add<PhysicsBody>(*entity, body);
    world.add<Transform>(*entity, transform);
    return *entity;
}

PhysicsBody fixed_box(Vec3 half) {
    PhysicsBody body;
    body.kind = PhysicsBodyKind::Fixed;
    body.shape = PhysicsShape::cuboid(half);
    return body;
}

TEST(NavBoxes, only_live_fixed_cuboids_are_boxes_in_name_order) {
    World world;
    spawn_body(world, "b", fixed_box({1.0F, 1.0F, 1.0F}), {.translation = {5.0F, 0.0F, 0.0F}});
    spawn_body(world, "a", fixed_box({0.5F, 0.5F, 0.5F}), {.translation = {-5.0F, 0.0F, 0.0F}});
    spawn_body(world, "dynamic", PhysicsBody::dynamic_cube(1.0F), {});
    PhysicsBody ball = fixed_box({1.0F, 1.0F, 1.0F});
    ball.shape = PhysicsShape::ball(1.0F);
    spawn_body(world, "ball", ball, {});
    const Entity gone = spawn_body(world, "gone", fixed_box({1.0F, 1.0F, 1.0F}), {});
    world.add<engine_api::RetiredEntity>(gone);

    const auto boxes = nav_boxes_from_world(world);
    ASSERT_EQ(boxes.size(), 2U);
    EXPECT_EQ(boxes[0].min, Vec3(-5.5F, -0.5F, -0.5F));
    EXPECT_EQ(boxes[1].max, Vec3(6.0F, 1.0F, 1.0F));
}

TEST(NavBoxes, a_turned_box_gives_the_box_around_its_corners_and_its_offset_turns_with_it) {
    World world;
    PhysicsBody body = fixed_box({2.0F, 0.5F, 1.0F});
    body.shape_offset = {1.0F, 0.0F, 0.0F};
    // A quarter turn about Y: +X becomes -Z.
    spawn_body(world, "turned", body, {.rotation = coresdk_math::Quat{0.0F, 0.70710678F, 0.0F, 0.70710678F}});
    const auto boxes = nav_boxes_from_world(world);
    ASSERT_EQ(boxes.size(), 1U);
    EXPECT_NEAR(boxes[0].min.x, -1.0F, 1e-5F);
    EXPECT_NEAR(boxes[0].max.x, 1.0F, 1e-5F);
    EXPECT_NEAR(boxes[0].min.z, -3.0F, 1e-5F);
    EXPECT_NEAR(boxes[0].max.z, 1.0F, 1e-5F);
}

Vec3 to_vec3(const nlohmann::json& value) {
    return {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
}

TEST(NavBoxesGolden, grids_built_from_the_world_match_the_rust_build) {
    std::ifstream file(RETREAT_NAV_GRID_GOLDEN);
    ASSERT_TRUE(file.good()) << "golden file missing: " << RETREAT_NAV_GRID_GOLDEN;
    const auto golden = nlohmann::json::parse(file);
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
        World world;
        std::uint32_t number = 0;
        for (const auto& box : entry["boxes"]) {
            const Vec3 low = to_vec3(box[0]);
            const Vec3 high = to_vec3(box[1]);
            spawn_body(world, "box" + std::to_string(number++), fixed_box((high - low) * 0.5F),
                       {.translation = (low + high) * 0.5F});
        }
        const auto grid = NavGrid::from_boxes(settings, nav_boxes_from_world(world));
        ASSERT_TRUE(grid.has_value()) << name;
        for (std::uint32_t row = 0; row < grid->rows(); ++row) {
            std::string text;
            for (std::uint32_t column = 0; column < grid->columns(); ++column) {
                text += grid->is_walkable(UVec2(column, row)) ? '.' : '#';
            }
            ASSERT_EQ(text, entry["walkable_rows"][row].get<std::string>()) << name << " row " << row;
        }
    }
}

}  // namespace
}  // namespace retreat::engine_nav
