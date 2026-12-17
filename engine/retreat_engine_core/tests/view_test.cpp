// Ports: camera.rs `an_orbit_stands_around_the_target_at_its_distance`,
// `a_camera_moved_in_update_is_drawn_there_in_the_same_frame`; render_smoothing.rs
// `a_jump_is_hidden_then_fades_and_a_long_one_shows_at_once`, `drawing_interpolates_between_the_ticks`;
// game_camera.rs `a_normal_camera_is_valid`, `position_equal_to_target_is_rejected`,
// `up_parallel_to_the_view_is_rejected`, `fov_outside_the_range_is_rejected`, `non_finite_values_are_rejected`.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <string>

#include "retreat_engine_api/game_camera.hpp"
#include "retreat_engine_api/scene_look.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_core/view_install.hpp"
#include "script_fixture.hpp"

namespace retreat::engine_core {
namespace {

using coresdk_math::Vec3;
using engine_api::GameCamera;
using engine_api::Transform;

float distance(Vec3 a, Vec3 b) {
    return coresdk_math::length(a - b);
}

GameCamera camera() {
    return GameCamera::looking_at({0.0F, 2.0F, 5.0F}, {});
}

std::string error_of(const GameCamera& bad) {
    const auto result = bad.validate();
    return result ? "" : result.error();
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

TEST(GameCameraRules, a_normal_camera_is_valid) {
    EXPECT_TRUE(camera().validate());
    EXPECT_EQ(camera().projection.fov_degrees, engine_api::default_fov_degrees);
    EXPECT_EQ(camera().up.y, 1.0F);
}

TEST(GameCameraRules, position_equal_to_target_is_rejected) {
    GameCamera bad = camera();
    bad.target = bad.position;
    EXPECT_TRUE(contains(error_of(bad), "the same point")) << error_of(bad);
}

TEST(GameCameraRules, up_parallel_to_the_view_is_rejected) {
    const GameCamera down = GameCamera::looking_at({0.0F, 5.0F, 0.0F}, {});
    EXPECT_TRUE(contains(error_of(down), "parallel to the view direction")) << error_of(down);
    GameCamera zero_up = camera();
    zero_up.up = {};
    EXPECT_TRUE(contains(error_of(zero_up), "zero vector")) << error_of(zero_up);
}

TEST(GameCameraRules, fov_outside_the_range_is_rejected) {
    for (const float fov : {0.0F, 0.5F, 180.0F, 400.0F}) {
        GameCamera bad = camera();
        bad.projection.fov_degrees = fov;
        EXPECT_TRUE(contains(error_of(bad), "fov must be from 1 to 179")) << error_of(bad);
    }
}

TEST(GameCameraRules, non_finite_values_are_rejected) {
    GameCamera bad = camera();
    bad.position.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_TRUE(contains(error_of(bad), "finite")) << error_of(bad);
    bad = camera();
    bad.projection.fov_degrees = std::numeric_limits<float>::infinity();
    EXPECT_TRUE(contains(error_of(bad), "finite")) << error_of(bad);
}

TEST(View, an_orbit_stands_around_the_target_at_its_distance) {
    const Vec3 target{1.0F, 2.0F, 3.0F};
    EXPECT_LT(distance(orbit_position(target, 0.0F, 0.0F, 2.0F), {1.0F, 2.0F, 5.0F}), 1e-5F);
    EXPECT_LT(distance(orbit_position(target, 90.0F, 0.0F, 2.0F), {3.0F, 2.0F, 3.0F}), 1e-5F);
    EXPECT_LT(distance(orbit_position(target, 0.0F, 90.0F, 2.0F), {1.0F, 4.0F, 3.0F}), 1e-5F);
    EXPECT_NEAR(distance(orbit_position(target, 37.0F, 21.0F, 4.5F), target), 4.5F, 1e-4F);
}

void follow(engine_api::World& world) {
    world.for_each_unordered<GameCamera>([](engine_api::Entity, GameCamera& moved) { moved.position.x += 1.0F; });
}

TEST(View, looking_along_up_still_points_at_the_target) {
    // A sun straight overhead: -Z has to point down, not stay horizontal.
    const auto q = engine_api::look_rotation({0.0F, -1.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    const float forward_y = -2.0F * ((q.y * q.z) - (q.w * q.x));
    EXPECT_NEAR(forward_y, -1.0F, 1.0e-5F);
}

TEST(View, a_camera_moved_in_update_is_drawn_there_in_the_same_frame) {
    engine_api::App app;
    install_engine_commands(app, 0);
    app.world().resource<EngineLog>().echo_to_stderr = false;
    install_view(app);
    app.add_system(engine_api::Schedule::Update, engine_api::system_desc("test.follow", &follow));
    const auto spawned = app.world().spawn_named("camera");
    ASSERT_TRUE(spawned);
    app.world().add<GameCamera>(*spawned, camera());
    AppRunner runner(app);
    ASSERT_TRUE(runner.start());
    for (int frame = 1; frame < 4; ++frame) {
        runner.update(0);
        const Vec3 wanted = app.world().get<const GameCamera>(*spawned).position;
        const Vec3 drawn = app.world().get<const engine_api::GlobalTransform>(*spawned).translation;
        EXPECT_EQ(distance(drawn, wanted), 0.0F) << "frame " << frame;
    }
}

TEST(View, fog_and_grading_commands_set_the_cameras_components) {
    engine_api::App app;
    install_engine_commands(app, 0);
    app.world().resource<EngineLog>().echo_to_stderr = false;
    install_view(app);
    engine_api::World& world = app.world();
    const auto spawned = world.spawn_named("cam");
    ASSERT_TRUE(spawned);
    world.add<GameCamera>(*spawned, camera());
    ASSERT_TRUE(engine_api::run_command_line(world, "camera.set_fog cam 0.1 0.2 0.3 14 46"));
    const auto* fog = world.try_get<const engine_api::DistanceFog>(*spawned);
    ASSERT_NE(fog, nullptr);
    EXPECT_EQ(fog->color.y, 0.2F);
    EXPECT_EQ(fog->start, 14.0F);
    EXPECT_EQ(fog->end, 46.0F);
    EXPECT_EQ(fog->alpha, 1.0F);
    EXPECT_FALSE(engine_api::run_command_line(world, "camera.set_fog cam 0 0 0 10 10"));
    EXPECT_FALSE(engine_api::run_command_line(world, "camera.set_fog cam 0 0 2 0 10"));
    ASSERT_TRUE(engine_api::run_command_line(world, "camera.clear_fog cam"));
    EXPECT_EQ(world.try_get<const engine_api::DistanceFog>(*spawned), nullptr);
    ASSERT_TRUE(engine_api::run_command_line(world, "camera.set_grading cam -0.5 1.25"));
    const auto* grading = world.try_get<const engine_api::ColorGrading>(*spawned);
    ASSERT_NE(grading, nullptr);
    EXPECT_EQ(grading->exposure, -0.5F);
    EXPECT_EQ(grading->post_saturation, 1.25F);
    EXPECT_FALSE(engine_api::run_command_line(world, "camera.set_grading cam 0 -1"));
    EXPECT_FALSE(engine_api::run_command_line(world, "camera.set_grading cam inf 1"));
}

TEST(Smoothing, a_jump_is_hidden_then_fades_and_a_long_one_shows_at_once) {
    const Vec3 offset = absorbed({}, {1.0F, 0.0F, 0.0F}, 2.0F);
    EXPECT_EQ(offset.x, -1.0F) << "drawn where it was";
    const Vec3 half = faded(offset, 0.1F, 0.1F);
    EXPECT_LT(distance(half, {-0.5F, 0.0F, 0.0F}), 1e-6F);
    EXPECT_EQ(distance(faded(offset, 1.0F, 0.0F), {}), 0.0F);
    EXPECT_EQ(distance(absorbed(half, {5.0F, 0.0F, 0.0F}, 2.0F), {}), 0.0F);
}

TEST(Smoothing, drawing_interpolates_between_the_ticks) {
    const Transform previous{};
    const Transform current{.translation = {2.0F, 0.0F, 0.0F}};
    EXPECT_EQ(between(previous, current, 0.25F).translation.x, 0.5F);
}

TEST(Smoothing, a_correction_is_hidden_in_the_drawn_pose_and_never_touches_the_simulation_pose) {
    engine_api::App app;
    install_engine_commands(app, 0);
    app.world().resource<EngineLog>().echo_to_stderr = false;
    install_view(app);
    engine_api::World& world = app.world();
    const auto spawned = world.spawn_named("thing");
    ASSERT_TRUE(spawned);
    world.add<Transform>(*spawned);
    AppRunner runner(app);
    ASSERT_TRUE(runner.start());
    ASSERT_TRUE(engine_api::run_command_line(world, "render.smooth thing 0.1 2"));
    constexpr engine_api::DurationNs tick_ns = 15'625'000;
    runner.update(tick_ns);
    runner.update(tick_ns);
    const auto before = poses_before_correction(world);
    world.get<Transform>(*spawned).translation.x = 1.0F;
    absorb_correction(world, before);
    // The replay that follows a correction runs ticks, which remember the corrected pose.
    runner.update(tick_ns);
    EXPECT_EQ(world.get<const Transform>(*spawned).translation.x, 1.0F);
    EXPECT_LT(std::abs(world.get<const engine_api::GlobalTransform>(*spawned).translation.x), 0.5F);
    EXPECT_TRUE(engine_api::run_command_line(world, "assert.drawn_position thing 0 0 0 0.5"));
    for (int frame = 0; frame < 120; ++frame) {
        runner.update(tick_ns);
    }
    EXPECT_NEAR(world.get<const engine_api::GlobalTransform>(*spawned).translation.x, 1.0F, 1e-3F);
}

}  // namespace
}  // namespace retreat::engine_core
