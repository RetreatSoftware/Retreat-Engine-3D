// The pure playback numbers. Ports of the Rust tests of audio.rs (`sound_has_ended`) and sound_events.rs (engine).
#include "retreat_engine_audio/mix.hpp"

#include <gtest/gtest.h>

namespace retreat::engine_audio {
namespace {

constexpr engine_api::DurationNs second = 1'000'000'000;

TEST(Mix, a_one_shot_ends_when_its_length_has_passed) {
    EXPECT_FALSE(sound_has_ended(second, second, second, false));
    EXPECT_FALSE(sound_has_ended(second, (2 * second) - 1, second, false));
    EXPECT_TRUE(sound_has_ended(second, 2 * second, second, false));
}

TEST(Mix, looping_sounds_never_end_by_themselves) {
    EXPECT_FALSE(sound_has_ended(0, 100 * second, second, true));
}

TEST(Mix, a_clock_that_went_backwards_does_not_end_the_sound) {
    EXPECT_FALSE(sound_has_ended(2 * second, second, 0, false));
}

TEST(Mix, clip_length_is_truncated_to_nanoseconds) {
    EXPECT_EQ(clip_length_ns(12'000, 48'000), second / 4);
    EXPECT_EQ(clip_length_ns(1'000, 44'100), 22'675'736);
    EXPECT_EQ(clip_length_ns(1'000, 0), 0);
}

TEST(Mix, a_source_to_one_side_is_louder_on_that_side_however_far) {
    const engine_api::SoundListener listener{.position = {0.0F, 0.0F, 0.0F}, .right = {1.0F, 0.0F, 0.0F}};
    for (const float distance : {1.0F, 10.0F, 40.0F}) {
        const engine_api::SoundPosition right{.position = {distance, 0.0F, 0.0F}, .reach = 50.0F};
        const SpeakerGains gains = speaker_gains(engine_api::spatial_mix(listener, right), 1.0F);
        EXPECT_GT(gains.right, gains.left) << distance;
        const engine_api::SoundPosition left{.position = {-distance, 0.0F, 0.0F}, .reach = 50.0F};
        const SpeakerGains mirrored = speaker_gains(engine_api::spatial_mix(listener, left), 1.0F);
        EXPECT_FLOAT_EQ(mirrored.left, gains.right) << distance;
        EXPECT_FLOAT_EQ(mirrored.right, gains.left) << distance;
    }
}

TEST(Mix, speaker_levels_ahead_and_to_one_side) {
    EXPECT_EQ(speaker_gains({.gain = 1.0F, .pan = 0.0F}, 1.0F), (SpeakerGains{.left = 0.75F, .right = 0.75F}));
    EXPECT_EQ(speaker_gains({.gain = 1.0F, .pan = 1.0F}, 1.0F), (SpeakerGains{.left = 0.5F, .right = 1.0F}));
    EXPECT_EQ(speaker_gains({.gain = 0.5F, .pan = -1.0F}, 2.0F), (SpeakerGains{.left = 1.0F, .right = 0.5F}));
}

}  // namespace
}  // namespace retreat::engine_audio
