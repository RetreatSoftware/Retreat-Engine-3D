// WAV files built in memory for the audio tests: 16-bit PCM, one value in every sample.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace retreat::engine_audio::testing {

inline void append(std::vector<std::byte>& out, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFFU));
    }
}

inline void append(std::vector<std::byte>& out, std::string_view text) {
    for (const char c : text) {
        out.push_back(static_cast<std::byte>(c));
    }
}

// A mono file of `frames` frames at `rate` frames a second, every sample `value`.
inline std::vector<std::byte> wav_bytes(std::uint32_t frames, std::uint32_t rate = 48'000,
                                        std::int16_t value = 16'384) {
    std::vector<std::byte> out;
    append(out, "RIFF");
    append(out, 36 + (frames * 2), 4);
    append(out, "WAVEfmt ");
    append(out, 16, 4);
    append(out, 1, 2);         // PCM
    append(out, 1, 2);         // channels
    append(out, rate, 4);      // frames a second
    append(out, rate * 2, 4);  // bytes a second
    append(out, 2, 2);         // bytes a frame
    append(out, 16, 2);        // bits a sample
    append(out, "data");
    append(out, frames * 2, 4);
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        append(out, static_cast<std::uint16_t>(value), 2);
    }
    return out;
}

}  // namespace retreat::engine_audio::testing
