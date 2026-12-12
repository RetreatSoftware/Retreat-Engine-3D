// The pure numbers of playback: speaker levels, sound lengths, when a one-shot is over.
#pragma once

#include <cstdint>

#include "retreat_engine_api/sound.hpp"
#include "retreat_engine_api/time.hpp"

namespace retreat::engine_audio {

// Level of the left and right speaker, 1.0 being the file's own level.
struct SpeakerGains {
    float left = 1.0F;
    float right = 1.0F;
    [[nodiscard]] bool operator==(const SpeakerGains&) const = default;
};

// How a positional sound of `volume` is heard: the Rust build's output (rodio's spatial source with the emitter one
// unit away), 0.75 on both speakers ahead, and 1.0 / 0.5 straight to one side. A sound without a position plays at
// `volume` on both.
[[nodiscard]] SpeakerGains speaker_gains(const engine_api::SoundMix& mix, float volume);

// The length of `frames` PCM frames at `rate` frames a second, truncated to nanoseconds (rodio's WAV rule).
[[nodiscard]] engine_api::DurationNs clip_length_ns(std::uint64_t frames, std::uint32_t rate);

// True when a one-shot that started at `started_at` is over at `now`. Looping sounds never end by themselves.
[[nodiscard]] bool sound_has_ended(engine_api::DurationNs started_at, engine_api::DurationNs now,
                                   engine_api::DurationNs length, bool looping);

}  // namespace retreat::engine_audio
