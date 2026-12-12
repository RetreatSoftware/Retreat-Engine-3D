// The one door to the audio library (miniaudio). It only makes sound: what is "playing" is decided by the engine from
// simulation time (audio.hpp), so every run behaves the same whatever this does.
//
// A muted output has no device: it decodes and mixes only when `read_frames` asks (tests). It needs no sound card and
// creates no browser AudioContext. With a device, miniaudio mixes on its own device thread natively (it touches only
// what this class owns) and on the main thread in the browser.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "retreat_engine_api/time.hpp"
#include "retreat_engine_audio/mix.hpp"

namespace retreat::engine_audio {

// A sound file's bytes, shared by the cache and every voice playing it.
using SoundBytes = std::shared_ptr<const std::vector<std::byte>>;

enum class AudioErrorCode : std::uint8_t {
    // The bytes are not a WAV file that can be decoded.
    Decode,
    // The library could not play it.
    Voice
};

struct AudioError {
    AudioErrorCode code = AudioErrorCode::Decode;
    std::string message;
};

// The length of a WAV file held in memory; the error says why it cannot be decoded.
[[nodiscard]] std::expected<engine_api::DurationNs, AudioError> wav_length(std::span<const std::byte> bytes);

struct VoiceShape {
    bool looping = false;
    // Positional sounds are averaged to mono before they are panned.
    bool mono = false;
};

class AudioOutput {
public:
    // Never null. Without `muted` it opens the default device; if that fails it is silent and `warning` says why.
    [[nodiscard]] static std::unique_ptr<AudioOutput> open(bool muted);

    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;
    AudioOutput(AudioOutput&&) = delete;
    AudioOutput& operator=(AudioOutput&&) = delete;
    ~AudioOutput();

    [[nodiscard]] bool has_device() const;
    // Empty unless something went wrong while opening.
    [[nodiscard]] const std::string& warning() const;

    // Starts a voice under `key`, at `gains`.
    [[nodiscard]] std::expected<void, AudioError> start(std::uint64_t key, SoundBytes bytes, VoiceShape shape,
                                                        SpeakerGains gains);
    void set_gains(std::uint64_t key, SpeakerGains gains);
    void stop(std::uint64_t key);
    [[nodiscard]] bool is_started(std::uint64_t key) const;
    // Keys of the voices, ascending.
    [[nodiscard]] std::vector<std::uint64_t> keys() const;

    // Mixes the next frames into `stereo` (interleaved left, right; 48 kHz). Only for an output without a device.
    void read_frames(std::span<float> stereo);

private:
    struct Impl;
    AudioOutput();
    std::unique_ptr<Impl> impl_;
};

}  // namespace retreat::engine_audio
