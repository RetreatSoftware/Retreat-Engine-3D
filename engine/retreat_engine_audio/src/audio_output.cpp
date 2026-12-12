#include "retreat_engine_audio/audio_output.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <map>
#include <utility>

namespace retreat::engine_audio {

namespace {

constexpr std::uint32_t mix_channels = 2;
constexpr std::uint32_t silent_sample_rate = 48'000;

std::string describe(ma_result result) {
    return ma_result_description(result);
}

std::unexpected<AudioError> failed(AudioErrorCode code, const std::string& what, ma_result result) {
    return std::unexpected(AudioError{.code = code, .message = what + ": " + describe(result)});
}

ma_decoder_config wav_decoder_config(std::uint32_t channels) {
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, channels, 0);
    config.encodingFormat = ma_encoding_format_wav;
    return config;
}

// A decoder over bytes it keeps alive, and the sound reading it. Uninitialised in reverse order.
struct Voice {
    SoundBytes bytes;
    ma_decoder decoder{};
    ma_sound sound{};
    bool decoder_ready = false;
    bool sound_ready = false;

    Voice() = default;
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;
    Voice(Voice&&) = delete;
    Voice& operator=(Voice&&) = delete;
    ~Voice() {
        if (sound_ready) {
            ma_sound_uninit(&sound);
        }
        if (decoder_ready) {
            ma_decoder_uninit(&decoder);
        }
    }
};

// miniaudio's balance pan lowers only the quieter side: the louder gain is the volume.
void apply_gains(ma_sound& sound, SpeakerGains gains) {
    const float louder = std::max(gains.left, gains.right);
    float pan = 0.0F;
    if (louder > 0.0F) {
        pan = gains.right >= gains.left ? 1.0F - (gains.left / louder) : (gains.right / louder) - 1.0F;
    }
    ma_sound_set_volume(&sound, louder);
    ma_sound_set_pan(&sound, pan);
}

}  // namespace

std::expected<engine_api::DurationNs, AudioError> wav_length(std::span<const std::byte> bytes) {
    const ma_decoder_config config = wav_decoder_config(0);
    ma_decoder decoder{};
    if (const ma_result result = ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder);
        result != MA_SUCCESS) {
        return failed(AudioErrorCode::Decode, "not a WAV file that can be decoded", result);
    }
    ma_uint64 frames = 0;
    const ma_result result = ma_decoder_get_length_in_pcm_frames(&decoder, &frames);
    const std::uint32_t rate = decoder.outputSampleRate;
    ma_decoder_uninit(&decoder);
    if (result != MA_SUCCESS) {
        return failed(AudioErrorCode::Decode, "its length cannot be read", result);
    }
    return clip_length_ns(frames, rate);
}

struct AudioOutput::Impl {
    ma_engine engine{};
    bool engine_ready = false;
    bool device = false;
    std::string warning;
    std::map<std::uint64_t, std::unique_ptr<Voice>> voices;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    // Voices go before the engine that mixes them.
    ~Impl() {
        voices.clear();
        if (engine_ready) {
            ma_engine_uninit(&engine);
        }
    }

    [[nodiscard]] ma_result init(bool with_device) {
        ma_engine_config config = ma_engine_config_init();
        if (with_device) {
            config.periodSizeInFrames = RETREAT_AUDIO_PERIOD_FRAMES;
        } else {
            config.noDevice = MA_TRUE;
            config.channels = mix_channels;
            config.sampleRate = silent_sample_rate;
        }
        const ma_result result = ma_engine_init(&config, &engine);
        engine_ready = result == MA_SUCCESS;
        device = engine_ready && with_device;
        return result;
    }
};

AudioOutput::AudioOutput() : impl_(std::make_unique<Impl>()) {}
AudioOutput::~AudioOutput() = default;

std::unique_ptr<AudioOutput> AudioOutput::open(bool muted) {
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): private constructor, owned at once
    std::unique_ptr<AudioOutput> output(new AudioOutput());
    Impl& impl = *output->impl_;
    if (!muted) {
        if (const ma_result result = impl.init(true); result != MA_SUCCESS) {
            impl.warning = "no audio device could be opened (" + describe(result) + "); sound is silent";
        }
    }
    if (!impl.engine_ready) {
        if (const ma_result result = impl.init(false); result != MA_SUCCESS) {
            impl.warning = "the audio engine could not start (" + describe(result) + "); sound is silent";
        }
    }
    return output;
}

bool AudioOutput::has_device() const {
    return impl_->device;
}

const std::string& AudioOutput::warning() const {
    return impl_->warning;
}

std::expected<void, AudioError> AudioOutput::start(std::uint64_t key, SoundBytes bytes, VoiceShape shape,
                                                   SpeakerGains gains) {
    if (!impl_->engine_ready) {
        return {};
    }
    auto voice = std::make_unique<Voice>();
    voice->bytes = std::move(bytes);
    const ma_decoder_config config = wav_decoder_config(shape.mono ? 1 : 0);
    ma_result result = ma_decoder_init_memory(voice->bytes->data(), voice->bytes->size(), &config, &voice->decoder);
    if (result != MA_SUCCESS) {
        return failed(AudioErrorCode::Decode, "cannot decode the sound", result);
    }
    voice->decoder_ready = true;
    result = ma_sound_init_from_data_source(&impl_->engine, &voice->decoder, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr,
                                            &voice->sound);
    if (result != MA_SUCCESS) {
        return failed(AudioErrorCode::Voice, "cannot create the voice", result);
    }
    voice->sound_ready = true;
    ma_sound_set_looping(&voice->sound, shape.looping ? MA_TRUE : MA_FALSE);
    apply_gains(voice->sound, gains);
    result = ma_sound_start(&voice->sound);
    if (result != MA_SUCCESS) {
        return failed(AudioErrorCode::Voice, "cannot start the voice", result);
    }
    impl_->voices.insert_or_assign(key, std::move(voice));
    return {};
}

void AudioOutput::set_gains(std::uint64_t key, SpeakerGains gains) {
    if (const auto found = impl_->voices.find(key); found != impl_->voices.end()) {
        apply_gains(found->second->sound, gains);
    }
}

void AudioOutput::stop(std::uint64_t key) {
    impl_->voices.erase(key);
}

bool AudioOutput::is_started(std::uint64_t key) const {
    return impl_->voices.contains(key);
}

std::vector<std::uint64_t> AudioOutput::keys() const {
    std::vector<std::uint64_t> keys;
    keys.reserve(impl_->voices.size());
    for (const auto& [key, voice] : impl_->voices) {
        keys.push_back(key);
    }
    return keys;
}

void AudioOutput::read_frames(std::span<float> stereo) {
    std::ranges::fill(stereo, 0.0F);
    if (impl_->engine_ready && !impl_->device) {
        ma_engine_read_pcm_frames(&impl_->engine, stereo.data(), stereo.size() / mix_channels, nullptr);
    }
}

}  // namespace retreat::engine_audio
