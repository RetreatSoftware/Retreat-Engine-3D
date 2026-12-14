// The animation and character commands on the sandbox's own Fox and human. Ported from the app tests of animation.rs
// (which used a hand-made rig) and from character_outfit.rs.
#include "retreat_engine_animation/animation.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_assets/asset_commands.hpp"
#include "retreat_engine_assets/fetch_backend.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_animation {
namespace {

struct Fixture {
    engine_api::App app;
    engine_core::AppRunner runner{app};

    Fixture() {
        engine_core::install_engine_commands(app, 0);
        engine_assets::install_asset_commands(
            app, std::make_unique<engine_assets::SyncAssetBackend>(engine_assets::folder_reader(RETREAT_TEST_ASSETS)),
            true);
        install_animation(app, true);
        EXPECT_TRUE(runner.start());
    }

    std::string run(std::string_view line) {
        const auto result = engine_api::run_command_line(app.world(), line);
        return result ? std::string() : result.error().message;
    }
    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            runner.update(15'625'000);
        }
    }
    /// Runs frames until the line succeeds; its last error when it never does.
    std::string wait_until(std::string_view line) {
        std::string error = run(line);
        for (int i = 0; i < 60 && !error.empty(); ++i) {
            frames(1);
            error = run(line);
        }
        return error;
    }
};

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

struct Fox : Fixture {
    Fox() {
        EXPECT_EQ(run("model.spawn fox models/Fox.glb 0 0 0 0.02"), "");
        EXPECT_EQ(wait_until("assert.animation_ready fox"), "");
    }
};

TEST(AnimationCommands, a_looping_clip_advances_one_tick_of_time_per_tick) {
    Fox f;
    ASSERT_EQ(f.run("animation.play fox Survey loop 1"), "");
    f.frames(2);
    EXPECT_EQ(f.run("assert.animation_playing fox Survey"), "");
    EXPECT_EQ(f.run("assert.animation_time fox Survey 0.03125"), "");
}

TEST(AnimationCommands, speed_scales_time_and_loops_wrap) {
    Fox f;
    ASSERT_EQ(f.run("animation.play fox Walk loop 2"), "");
    f.frames(32);  // 1 s of clip time on a 0.708333 s clip
    EXPECT_EQ(f.run("assert.animation_time fox Walk 0.2916667"), "");
}

TEST(AnimationCommands, a_one_shot_leaves_the_list_when_it_ends) {
    Fox f;
    ASSERT_EQ(f.run("animation.play fox Walk once 1"), "");
    f.frames(40);
    EXPECT_EQ(f.run("assert.animation_playing fox Walk"), "");
    f.frames(8);
    EXPECT_TRUE(contains(f.run("assert.animation_playing fox Walk"), "is not playing `Walk`; playing: (nothing)"));
}

TEST(AnimationCommands, a_blend_lists_both_clips_with_their_weights) {
    Fox f;
    ASSERT_EQ(f.run("animation.blend fox Walk Run 0.25"), "");
    EXPECT_EQ(f.run("assert.animation_weight fox Walk 0.75"), "");
    EXPECT_EQ(f.run("assert.animation_weight fox Run 0.25"), "");
    EXPECT_EQ(f.run("animation.stop fox"), "");
}

TEST(AnimationCommands, errors_name_the_clips_and_the_choices) {
    Fox f;
    EXPECT_TRUE(
        contains(f.run("animation.play fox Fly loop 1"), "no animation clip `Fly`; its clips: Run, Survey, Walk"));
    EXPECT_TRUE(contains(f.run("animation.play fox Walk twice 1"), "must be `once` or `loop`"));
    EXPECT_TRUE(contains(f.run("animation.play fox Walk loop 9"), "speed of clip `Walk` must be from 0 to 4"));
    EXPECT_TRUE(contains(f.run("animation.blend fox Walk Run 2"), "weight of clip"));
    EXPECT_TRUE(contains(f.run("animation.play nobody Walk loop 1"), "no entity is named `nobody`"));
    ASSERT_EQ(f.run("animation.mask fox tail tail_01"), "");
    EXPECT_TRUE(contains(f.run("assert.animation_ready fox"),
                         "bone mask `tail` names joints the model does not have: tail_01"));
}

TEST(AnimationCommands, an_entity_that_is_not_a_model_cannot_animate) {
    Fixture f;
    ASSERT_TRUE(f.app.world().spawn_named("plain"));
    EXPECT_TRUE(contains(f.run("animation.play plain Walk loop 1"), "not a glTF model"));
}

/// An entity `hero` wearing the sandbox's human, its clips from the animation file.
struct Hero : Fixture {
    Hero() {
        EXPECT_TRUE(app.world().spawn_named("hero"));
        EXPECT_EQ(run("visual.set_character hero shape 1 0 0"), "");
        EXPECT_EQ(run("visual.use_clips hero models/character/animations/character_animations.glb"), "");
        EXPECT_EQ(run("visual.set_character hero models/character/body/character_skinned.glb 1 0 0"), "");
        EXPECT_EQ(wait_until("assert.visual_ready hero"), "");
        EXPECT_EQ(wait_until("assert.animation_ready hero/visual"), "");
    }
    bool failed() {
        return app.world().resource<engine_core::PendingCommandWork>().is_busy();
    }
};

TEST(Outfit, rigid_and_skinned_pieces_bind_and_parts_hide_and_show_again) {
    Hero f;
    EXPECT_EQ(f.run("assert.outfit_ready hero 0"), "");
    ASSERT_EQ(f.run("visual.attach hero models/items/chain_shirt.glb skinned"), "");
    ASSERT_EQ(f.run("visual.attach hero models/items/short_sword.glb socket_hand_r"), "");
    ASSERT_EQ(f.run("visual.hide_part hero body_torso"), "");
    EXPECT_EQ(f.wait_until("assert.outfit_ready hero 2"), "");
    EXPECT_EQ(f.run("assert.part_hidden hero body_torso true"), "");
    EXPECT_EQ(f.run("assert.part_hidden hero body_legs false"), "");
    EXPECT_TRUE(contains(f.run("assert.part_hidden hero body_wings true"), "has no part `body_wings`"));
    ASSERT_EQ(f.run("visual.clear_outfit hero"), "");
    EXPECT_EQ(f.wait_until("assert.outfit_ready hero 0"), "");
    f.frames(1);
    EXPECT_EQ(f.run("assert.part_hidden hero body_torso false"), "");
    EXPECT_FALSE(f.app.world().find_by_name("hero/outfit/0"));
}

TEST(Outfit, a_missing_joint_names_the_joints_that_exist) {
    Hero f;
    ASSERT_EQ(f.run("visual.attach hero models/items/short_sword.glb socket_tail"), "");
    f.frames(5);
    EXPECT_TRUE(contains(f.run("assert.outfit_ready hero 1"), "0 bound"));
}

TEST(Outfit, a_piece_that_cannot_spawn_keeps_its_slot) {
    Hero f;
    ASSERT_EQ(f.run("visual.attach hero models/items/short_sword.txt socket_hand_r"), "");
    ASSERT_EQ(f.run("visual.attach hero models/items/short_sword.glb socket_hand_r"), "");
    EXPECT_EQ(f.wait_until("assert.outfit_ready hero 1"), "");
    ASSERT_EQ(f.run("visual.attach hero models/items/round_shield.glb socket_forearm_l"), "");
    EXPECT_EQ(f.wait_until("assert.outfit_ready hero 2"), "");
}

TEST(Outfit, a_shape_visual_reports_a_missing_joint) {
    Fixture f;
    ASSERT_TRUE(f.app.world().spawn_named("box"));
    ASSERT_EQ(f.run("visual.set_character box shape 1 0 0"), "");
    ASSERT_EQ(f.run("visual.attach box models/items/short_sword.glb socket_hand_r"), "");
    f.frames(5);
    EXPECT_TRUE(contains(f.run("assert.outfit_ready box 1"), "0 bound"));
    EXPECT_TRUE(contains(f.run("visual.set_character nobody shape x 0 0"), "x"));
    EXPECT_FALSE(contains(f.run("visual.set_character nobody shape x 0 0"), "no entity"));
}

}  // namespace
}  // namespace retreat::engine_animation
