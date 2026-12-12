// What miniaudio actually mixes, read back from an output without a device (no sound card needed).
#include <gtest/gtest.h>

#include <array>
#include <memory>

#include "retreat_engine_audio/audio_output.hpp"
#include "wav_bytes.hpp"

namespace retreat::engine_audio {
namespace {

using testing::wav_bytes;

SoundBytes clip(std::uint32_t frames) {
    return std::make_shared<const std::vector<std::byte>>(wav_bytes(frames));
}

// The last stereo frame of the next 256.
std::array<float, 2> mixed(AudioOutput& output) {
    std::array<float, 512> frames{};
    output.read_frames(frames);
    return {frames[510], frames[511]};
}

void expect_levels(AudioOutput& output, float left, float right) {
    const auto frame = mixed(output);
    EXPECT_NEAR(frame[0], left, 0.01F);
    EXPECT_NEAR(frame[1], right, 0.01F);
}

TEST(Output, a_muted_output_has_no_device) {
    const auto output = AudioOutput::open(true);
    EXPECT_FALSE(output->has_device());
    EXPECT_EQ(output->warning(), "");
}

TEST(Output, voices_are_mixed_at_their_speaker_levels_and_follow_changes) {
    const auto output = AudioOutput::open(true);
    ASSERT_TRUE(output->start(1, clip(48'000), {.looping = false, .mono = true}, {.left = 1.0F, .right = 0.5F}));
    EXPECT_TRUE(output->is_started(1));
    expect_levels(*output, 0.5F, 0.25F);
    output->set_gains(1, {.left = 0.2F, .right = 0.8F});
    expect_levels(*output, 0.1F, 0.4F);
    output->set_gains(1, {.left = 0.0F, .right = 0.0F});
    expect_levels(*output, 0.0F, 0.0F);
    output->stop(1);
    EXPECT_FALSE(output->is_started(1));
    EXPECT_TRUE(output->keys().empty());
}

TEST(Output, a_looping_voice_goes_on_past_its_length_and_a_one_shot_does_not) {
    const auto output = AudioOutput::open(true);
    ASSERT_TRUE(output->start(1, clip(100), {.looping = true, .mono = false}, {.left = 1.0F, .right = 1.0F}));
    static_cast<void>(mixed(*output));
    expect_levels(*output, 0.5F, 0.5F);
    output->stop(1);
    ASSERT_TRUE(output->start(2, clip(100), {.looping = false, .mono = false}, {.left = 1.0F, .right = 1.0F}));
    static_cast<void>(mixed(*output));
    expect_levels(*output, 0.0F, 0.0F);
}

TEST(Output, two_outputs_do_not_share_voices) {
    const auto first = AudioOutput::open(true);
    const auto second = AudioOutput::open(true);
    ASSERT_TRUE(first->start(1, clip(48'000), {}, {.left = 1.0F, .right = 1.0F}));
    expect_levels(*second, 0.0F, 0.0F);
    expect_levels(*first, 0.5F, 0.5F);
}

TEST(Output, bytes_that_are_not_a_wav_file_are_an_error) {
    const auto output = AudioOutput::open(true);
    const auto junk = std::make_shared<const std::vector<std::byte>>(32, std::byte{7});
    const auto started = output->start(1, junk, {}, {});
    ASSERT_FALSE(started.has_value());
    EXPECT_NE(started.error().message.find("cannot decode the sound"), std::string::npos) << started.error().message;
    EXPECT_FALSE(wav_length(*junk).has_value());
    const auto length = wav_length(wav_bytes(12'000));
    ASSERT_TRUE(length.has_value());
    EXPECT_EQ(*length, 250'000'000);
}

}  // namespace
}  // namespace retreat::engine_audio
