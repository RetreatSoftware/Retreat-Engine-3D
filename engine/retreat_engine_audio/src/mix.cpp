#include "retreat_engine_audio/mix.hpp"

namespace retreat::engine_audio {

SpeakerGains speaker_gains(const engine_api::SoundMix& mix, float volume) {
    const float level = volume * mix.gain;
    return SpeakerGains{.left = level * (0.75F - (0.25F * mix.pan)), .right = level * (0.75F + (0.25F * mix.pan))};
}

engine_api::DurationNs clip_length_ns(std::uint64_t frames, std::uint32_t rate) {
    if (rate == 0) {
        return 0;
    }
    constexpr std::uint64_t second_ns = 1'000'000'000;
    const std::uint64_t whole = (frames / rate) * second_ns;
    const std::uint64_t rest = ((frames % rate) * second_ns) / rate;
    return static_cast<engine_api::DurationNs>(whole + rest);
}

bool sound_has_ended(engine_api::DurationNs started_at, engine_api::DurationNs now, engine_api::DurationNs length,
                     bool looping) {
    return !looping && now >= started_at && now - started_at >= length;
}

}  // namespace retreat::engine_audio
