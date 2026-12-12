// Audio playback in the engine (Rust: audio.rs, sound_events.rs): plays the contract's sounds (sound.hpp) and keeps
// the LOGICAL playing set that scripts assert on. A one-shot sound is despawned once its file's length has passed on
// the fixed clock, so whether it is playing never depends on a sound card or on the platform.
//
// Commands: `audio.play <name> <path> <volume> <once|loop>` (holds a script until the file has loaded),
// `audio.music <name> <path> <volume>`, `audio.stop <name>`, `audio.stop_all`, `audio.volume <name> <volume>`,
// `audio.status`, `audio.event <id> <path> <volume> <x> <y> <z> <reach>`, `assert.audio_playing <name>`,
// `assert.audio_not_playing <name>`, `assert.audio_volume <name> <volume>`, `assert.audio_events <count>`,
// `assert.audio_played <path> [count]`, `assert.audio_mix <name> <gain> <pan>`.
// C++ only: `audio.listener <x> <y> <z> <right_x> <right_y> <right_z>` (where positional sounds are heard from, until
// cameras exist: task R3 makes the first camera by name the listener and removes this command) and
// `assert.audio_output <device|silent>` (whether a sound device is open).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/sound.hpp"
#include "retreat_engine_audio/audio_output.hpp"
#include "retreat_engine_core/asset_source.hpp"
#include "retreat_engine_core/once_queue.hpp"

namespace retreat::engine_audio {

// The file ending `SoundPlayback::path` must have.
inline constexpr std::string_view sound_file_extension = "wav";
// Start of the name of an event's sound entity.
inline constexpr std::string_view sound_event_name_prefix = "sound/";
// The set of the FixedLast system that takes SoundEvents requests: the net task counts its tick after it.
inline constexpr std::string_view take_sound_requests_set = "sound.take_requests";

// One sound file, loaded once and kept.
struct SoundClip {
    std::string path;
    std::shared_ptr<engine_core::AssetLoad> load;
    // Set once decoded.
    SoundBytes bytes;
    engine_api::DurationNs length_ns = 0;
    std::optional<std::string> error;

    [[nodiscard]] bool is_settled() const {
        return bytes != nullptr || error.has_value();
    }
};

// A sound a script command waits for: the script holds until its file has loaded or failed.
struct SoundScriptWait {
    std::string name;
    std::shared_ptr<SoundClip> clip;
};

// Engine bookkeeping on a sound entity (a component). Local to this machine.
struct SoundState {
    // Names the voice. Never reused.
    std::uint64_t voice = 0;
    // FixedTime::elapsed_ns when the sound started: the logical clock.
    engine_api::DurationNs started_at = 0;
    std::shared_ptr<SoundClip> clip;
};

// A resource.
struct AudioState {  // NOLINT(bugprone-exception-escape): MSVC's std::map allocates when moved
    std::unique_ptr<AudioOutput> output;
    // By asset path. A failed load is dropped, so the next request tries again.
    std::map<std::string, std::shared_ptr<SoundClip>> clips;
    std::vector<SoundScriptWait> script_waits;
    std::uint64_t next_voice = 1;
    std::optional<engine_api::SoundListener> listener;
    // True when this run was asked to stay silent (a script or --headless without --sound).
    bool muted = false;
};

// A resource: what this machine heard of the sound events.
struct SoundEventLog {  // NOLINT(bugprone-exception-escape): MSVC's std::map allocates when moved
    engine_core::OnceQueue<engine_api::SoundEvent> queue;
    std::uint64_t played = 0;
    std::map<std::string, std::uint64_t> played_by_path;
};

// Adds the audio systems and commands (install id `engine.audio`). Requires install_engine_commands first. Files come
// from the Assets resource the platform layer fills. `muted`: open no sound device.
void install_audio(engine_api::App& app, bool muted);

}  // namespace retreat::engine_audio
