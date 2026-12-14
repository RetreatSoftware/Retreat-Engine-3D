// The pure rules: playback validation, pose times, sampling and blending. Ported from animation_playback.rs and the
// pure tests of animation.rs (the masked layer test drives blend_pose where Rust drove Bevy's player).
#include "retreat_engine_animation/pose.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

#include "retreat_engine_animation/character.hpp"

namespace retreat::engine_animation {
namespace {

using engine_api::AnimationPlayback;
using engine_api::AnimationSetup;
using engine_api::BoneMask;
using engine_api::ClipPlayback;
using engine_api::masked_layer_weight;
using engine_api::VisualAttachment;
using engine_assets::AnimationChannel;
using engine_assets::AnimationPath;
using engine_assets::Interpolation;
using engine_assets::ModelAnimation;

TEST(PoseTime, looping_clips_wrap_and_one_shots_hold_before_the_end) {
    EXPECT_NEAR(clip_pose_time(2.5F, 1.0F, true), 0.5F, 1e-6F);
    EXPECT_FLOAT_EQ(clip_pose_time(0.25F, 1.0F, false), 0.25F);
    EXPECT_LT(clip_pose_time(5.0F, 1.0F, false), 1.0F);
    EXPECT_FLOAT_EQ(clip_pose_time(5.0F, 0.0F, true), 0.0F);
    EXPECT_FLOAT_EQ(clip_pose_time(-1.0F, 2.0F, false), 0.0F);
}

TEST(PoseTime, only_non_looping_clips_finish) {
    const ClipPlayback once = ClipPlayback::once("Walk");
    EXPECT_TRUE(one_shot_finished(once, 1.0F, 1.0F));
    EXPECT_FALSE(one_shot_finished(once, 0.99F, 1.0F));
    EXPECT_FALSE(one_shot_finished(ClipPlayback::loop("Walk"), 10.0F, 1.0F));
    ClipPlayback held = ClipPlayback::once("Walk");
    held.time = 5.0F;
    EXPECT_FALSE(one_shot_finished(held, 5.0F, 1.0F)) << "a caller's time never finishes";
}

TEST(Playback, a_layer_at_weight_w_replaces_w_of_the_pose_below) {
    const float weight = masked_layer_weight(0.25F, 0.25F);
    EXPECT_NEAR(weight / (1.0F + weight), 0.25F, 1e-6F);
    const float one = masked_layer_weight(0.3F, 0.6F);
    EXPECT_NEAR((2.0F * one) / (1.0F + (2.0F * one)), 0.6F, 1e-6F);
    const float full = masked_layer_weight(1.0F, 1.0F);
    EXPECT_TRUE(std::isfinite(full));
    EXPECT_GT(full / (1.0F + full), 0.9999F);
    EXPECT_FLOAT_EQ(masked_layer_weight(0.0F, 1.0F), 0.0F);
    EXPECT_FLOAT_EQ(masked_layer_weight(1.0F, 0.0F), 0.0F);
}

std::string error_of(const AnimationPlayback& playback) {
    const auto valid = playback.validate();
    return valid ? std::string() : valid.error();
}

TEST(Playback, setups_name_their_masks_once_and_find_layers) {
    const BoneMask arms{.name = "arms", .joints = {"spine"}};
    const BoneMask upper{.name = "upper", .joints = {"spine"}};
    const AnimationSetup setup{.masks = {arms, upper}};
    EXPECT_TRUE(setup.validate());
    EXPECT_EQ(setup.layer_of(std::nullopt), 0U);
    EXPECT_EQ(setup.layer_of("upper"), 2U);
    EXPECT_FALSE(setup.layer_of("legs"));
    const auto twice = AnimationSetup{.masks = {arms, arms}}.validate();
    ASSERT_FALSE(twice);
    EXPECT_NE(twice.error().find("listed twice"), std::string::npos);
    const auto empty = AnimationSetup{.masks = {BoneMask{.name = "arms", .joints = {}}}}.validate();
    ASSERT_FALSE(empty);
    EXPECT_NE(empty.error().find("lists no joints"), std::string::npos);
}

TEST(Playback, a_valid_blend_passes_and_bad_values_are_rejected) {
    EXPECT_EQ(error_of({}), "") << "an empty list is valid (hold the pose)";
    ClipPlayback walk = ClipPlayback::loop("Walk");
    walk.weight = 0.25F;
    ClipPlayback run = ClipPlayback::loop("Run");
    run.weight = 0.75F;
    run.speed = 2.0F;
    EXPECT_EQ(error_of({.clips = {walk, run}}), "");

    ClipPlayback heavy = ClipPlayback::once("Walk");
    heavy.weight = 1.5F;
    EXPECT_NE(error_of({.clips = {heavy}}).find("weight of clip `Walk` must be from 0 to 1, got 1.5"),
              std::string::npos);
    ClipPlayback fast = ClipPlayback::once("Walk");
    fast.speed = std::nanf("");
    EXPECT_NE(error_of({.clips = {fast}}).find("speed of clip `Walk` must be from 0 to 4"), std::string::npos);
    ClipPlayback early = ClipPlayback::once("Walk");
    early.time = -1.0F;
    EXPECT_NE(error_of({.clips = {early}}).find("time of clip `Walk`"), std::string::npos);
    EXPECT_NE(error_of({.clips = {ClipPlayback::once("  ")}}).find("must not be empty"), std::string::npos);
    EXPECT_NE(error_of({.clips = {ClipPlayback::once("Walk"), ClipPlayback::loop("Walk")}})
                  .find("clip `Walk` is listed twice"),
              std::string::npos);
}

TEST(Playback, node_weights_put_each_clip_in_its_layer) {
    const AnimationSetup setup{.masks = {BoneMask{.name = "upper", .joints = {"spine"}}}};
    ClipPlayback walk = ClipPlayback::loop("walk");
    walk.weight = 0.25F;
    ClipPlayback run = ClipPlayback::loop("run");
    run.weight = 0.75F;
    ClipPlayback slash = ClipPlayback::once("slash");
    slash.weight = 0.5F;
    slash.mask = "upper";
    const std::vector<ClipPlayback> clips{walk, run, slash};
    const auto weights = layer_weights(clips, setup);
    ASSERT_EQ(weights.size(), 3U);
    EXPECT_EQ(weights[0].layer, 0U);
    EXPECT_FLOAT_EQ(weights[0].weight, 0.25F);
    EXPECT_FLOAT_EQ(weights[1].weight, 0.75F);
    EXPECT_EQ(weights[2].layer, 1U);
    EXPECT_NEAR(weights[2].weight, 1.0F, 1e-4F) << "0.5 of the pose: equal weight with below";
}

// A rotation of `angle` radians about X (axis 0) or Y (axis 1).
CurveValue turn(int axis, float angle) {
    CurveValue q{0.0F, 0.0F, 0.0F, std::cos(angle * 0.5F)};
    q[static_cast<std::size_t>(axis)] = std::sin(angle * 0.5F);
    return q;
}

// Turns nodes 0 and 1 to `value`.
ModelAnimation turning(const CurveValue& value) {
    ModelAnimation clip{.duration = 0.0F};
    for (std::uint32_t node = 0; node < 2; ++node) {
        clip.channels.push_back({.node = node, .path = AnimationPath::Rotation, .times = {0.0F}, .values = {value}});
    }
    return clip;
}

float alignment(const CurveValue& a, const CurveValue& b) {
    return std::abs((a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]) + (a[3] * b[3]));
}

TEST(Blend, a_masked_layer_moves_only_its_joints_by_its_weight) {
    const CurveValue x = turn(0, 1.0F);
    const CurveValue y = turn(1, 1.0F);
    const ModelAnimation base = turning(x);
    const ModelAnimation over = turning(y);
    const std::vector<std::uint32_t> masks{0, 1};  // node 1 is in mask 0
    const AnimationSetup setup{.masks = {BoneMask{.name = "only_b", .joints = {"b"}}}};
    const auto posed = [&](float layer_weight) {
        ClipPlayback on_top = ClipPlayback::loop("over");
        on_top.weight = layer_weight;
        on_top.mask = "only_b";
        const std::vector<ClipPlayback> listed{ClipPlayback::loop("base"), on_top};
        const auto weights = layer_weights(listed, setup);
        const std::vector<PlayingClip> clips{{.animation = &base, .layer = weights[0]},
                                             {.animation = &over, .layer = weights[1]}};
        return blend_pose(clips, masks, 2, 1);
    };
    const auto full = posed(1.0F);
    EXPECT_GT(alignment(*full[0].rotation, x), 0.99999F);
    EXPECT_GT(alignment(*full[1].rotation, y), 0.99999F);
    const auto half = posed(0.5F);
    EXPECT_GT(alignment(*half[0].rotation, x), 0.99999F);
    CurveValue between{};
    float length = 0.0F;
    for (std::size_t i = 0; i < 4; ++i) {
        between[i] = x[i] + y[i];
        length += between[i] * between[i];
    }
    for (float& part : between) {
        part /= std::sqrt(length);
    }
    EXPECT_GT(alignment(*half[1].rotation, between), 0.9999F);
    EXPECT_GT(alignment(*posed(0.0F)[1].rotation, x), 0.99999F);
    EXPECT_FALSE(full[0].translation) << "a property no clip moves is left alone";
}

TEST(Blend, zero_weights_write_nothing_and_base_weights_below_one_still_average_fully) {
    const ModelAnimation clip = turning(turn(0, 1.0F));
    std::vector<PlayingClip> clips{{.animation = &clip, .layer = {.layer = 0, .weight = 0.0F}}};
    EXPECT_FALSE(blend_pose(clips, {}, 2, 0)[0].rotation);
    clips[0].layer.weight = 0.25F;
    EXPECT_GT(alignment(*blend_pose(clips, {}, 2, 0)[0].rotation, turn(0, 1.0F)), 0.99999F);
}

TEST(Sample, keys_hold_outside_their_times_and_steps_do_not_interpolate) {
    AnimationChannel channel{.times = {1.0F, 2.0F}, .values = {{0.0F, 0.0F, 0.0F, 0.0F}, {4.0F, 0.0F, 0.0F, 0.0F}}};
    EXPECT_FLOAT_EQ(sample_channel(channel, 0.0F)[0], 0.0F);
    EXPECT_FLOAT_EQ(sample_channel(channel, 1.5F)[0], 2.0F);
    EXPECT_FLOAT_EQ(sample_channel(channel, 3.0F)[0], 4.0F);
    channel.interpolation = Interpolation::Step;
    EXPECT_FLOAT_EQ(sample_channel(channel, 1.9F)[0], 0.0F);
}

engine_assets::ModelData tree(std::vector<std::pair<std::string, std::vector<std::uint32_t>>> nodes) {
    engine_assets::ModelData data;
    for (auto& [name, children] : nodes) {
        data.nodes.push_back({.name = name, .children = children});
    }
    data.roots = {0};
    return data;
}

TEST(ClipFile, binds_from_its_animation_root_wherever_the_model_has_it) {
    engine_assets::ModelData clips = tree({{"rig", {1}}, {"hip", {}}});
    clips.animations.push_back(turning(turn(0, 1.0F)));
    const engine_assets::ModelData wrapped = tree({{"wrapper", {1}}, {"rig", {2}}, {"hip", {}}});
    const auto matched = match_clip_nodes(wrapped, clips);
    ASSERT_TRUE(matched);
    EXPECT_EQ(*matched, (std::vector<std::vector<std::uint32_t>>{{1}, {2}}));
    const auto missing = match_clip_nodes(tree({{"armature", {}}}), clips);
    ASSERT_FALSE(missing);
    EXPECT_NE(missing.error().find("root node `rig` is not in the model"), std::string::npos);
}

TEST(Outfit, an_unchanged_attachment_keeps_its_piece) {
    const auto item = [](const char* model) { return VisualAttachment{.model = model}; };
    const std::vector<VisualAttachment> old{item("shirt"), item("sword"), item("sword")};
    const std::vector<VisualAttachment> wanted{item("sword"), item("boots"), item("shirt"), item("sword"),
                                               item("sword")};
    const std::vector<std::optional<std::size_t>> expected{1U, std::nullopt, 0U, 2U, std::nullopt};
    EXPECT_EQ(kept_pieces(old, wanted), expected);
}

}  // namespace
}  // namespace retreat::engine_animation
