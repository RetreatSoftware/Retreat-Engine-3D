// Ports of the Rust tests in sound_playback.rs (constructors_set_kind_and_looping, volume_and_path_are_validated)
// and sound_events.rs (near_sounds_are_full_and_far_ones_fade_to_silence, direction_is_left_or_right_of_the_listener,
// positions_are_validated).
#include "retreat_engine_api/sound.hpp"

#include <gtest/gtest.h>

#include <limits>

#include "retreat_engine_api/number_text.hpp"

namespace retreat::engine_api {
namespace {

using coresdk_math::Vec3;

TEST(Sound, constructors_set_kind_and_looping) {
    const auto effect = SoundPlayback::effect("sounds/beep.wav");
    EXPECT_EQ(effect.kind, SoundKind::Effect);
    EXPECT_FALSE(effect.looping);
    const auto music = SoundPlayback::music("sounds/tone.wav");
    EXPECT_EQ(music.kind, SoundKind::Music);
    EXPECT_TRUE(music.looping);
    EXPECT_EQ(music.volume, 1.0F);
}

TEST(Sound, volume_and_path_are_validated) {
    EXPECT_TRUE(SoundPlayback::effect("a.wav").validate().has_value());
    auto sound = SoundPlayback::effect("a.wav");
    for (const float volume :
         {-0.1F, 2.5F, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        sound.volume = volume;
        const auto result = sound.validate();
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().message.find("volume must be from 0 to 2"), std::string::npos);
    }
    EXPECT_EQ(SoundPlayback::effect("  ").validate().error().message, "sound path must not be empty");
}

SoundMix mix(float x, float z) {
    return spatial_mix(SoundListener{}, SoundPosition{.position = Vec3{x, 0.0F, z}, .reach = 24.0F});
}

TEST(Sound, near_sounds_are_full_and_far_ones_fade_to_silence) {
    EXPECT_EQ(mix(0.0F, -1.0F).gain, 1.0F);
    EXPECT_EQ(mix(0.0F, -4.0F).gain, 1.0F);
    EXPECT_EQ(mix(0.0F, -14.0F).gain, 0.25F);
    EXPECT_EQ(mix(0.0F, -24.0F).gain, 0.0F);
    EXPECT_EQ(mix(0.0F, -90.0F).gain, 0.0F);
}

TEST(Sound, direction_is_left_or_right_of_the_listener) {
    EXPECT_EQ(mix(5.0F, 0.0F).pan, 1.0F);
    EXPECT_EQ(mix(-5.0F, 0.0F).pan, -1.0F);
    EXPECT_EQ(mix(0.0F, -5.0F).pan, 0.0F);
    EXPECT_EQ(mix(0.0F, 0.0F).pan, 0.0F);
}

TEST(Sound, positions_are_validated) {
    SoundPosition at{.position = Vec3{}, .reach = default_sound_reach};
    EXPECT_TRUE(at.validate().has_value());
    at.reach = 1.0F;
    EXPECT_EQ(at.validate().error().message, "sound reach must be above 4, got 1");
    at.position.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(at.validate().error().message, "sound position must be finite, got [NaN, 0, 0]");
}

TEST(NumberText, floats_print_as_rust_prints_them) {
    EXPECT_EQ(display_number(0.2F), "0.2");
    EXPECT_EQ(display_number(2.0F), "2");
    EXPECT_EQ(display_number(-0.0F), "-0");
    EXPECT_EQ(display_number(1.0e10F), "10000000000");
    EXPECT_EQ(display_fixed(0.3834F, 3), "0.383");
    EXPECT_EQ(display_fixed(1.0F, 3), "1.000");
}

}  // namespace
}  // namespace retreat::engine_api
