// How game code and modules ask for a sound, without naming the audio library (Rust: sound_playback.rs and
// sound_events.rs).
//
// A looping or one-shot sound is an entity with a unique name and a `SoundPlayback`: the engine
// (retreat_engine_audio) starts it and despawns it when a one-shot has finished, so "the entity exists" is the logical
// answer to "is it playing?", computed from simulation time, never from the sound card. To stop one, despawn it (or
// `audio.stop <name>`). The sound entity is local to a machine: never part of a rollback snapshot or replicated.
//
// One-shot events: call `SoundEvents::play` from the SIMULATION (a command or fixed-tick system), replays included.
// The engine plays each `id` once per machine, so a rewind that runs a shot again neither repeats nor loses its
// sound. Derive the id from what happened (`<projectile>/boom`, `<shooter>/shot/<count>`). The sound of an event is
// an entity named `sound/<id>`. A sound predicted by mistake cannot be taken back. Playing never changes simulation
// state. A `play()` from a FixedLast system after `sound.take_requests` waits one tick.
//
// A sound with a `SoundPosition` is quieter with distance and comes from its side (left/right only). Output is muted
// under command scripts and `--headless` (`--sound` / `?sound=1` turns it on); browsers stay silent until the first
// click or key press.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/effect_time.hpp"

namespace retreat::engine_api {

// Largest volume accepted (1.0 is the file's own level).
inline constexpr float max_sound_volume = 2.0F;
// Within this distance of the listener a positional sound has its full volume.
inline constexpr float sound_full_volume_distance = 4.0F;
// A reach that suits a small arena.
inline constexpr float default_sound_reach = 50.0F;

// What a sound is for. At most one Music plays at a time: starting music stops the music that was playing.
enum class SoundKind : std::uint8_t { Effect, Music };

enum class SoundErrorCode : std::uint8_t { EmptyPath, BadVolume, BadPosition, BadReach };

struct SoundError {
    SoundErrorCode code = SoundErrorCode::EmptyPath;
    std::string message;
};

// A sound to play. Read once, when it starts, except `volume`, which can be changed while it plays.
struct SoundPlayback {
    // Inside the app's assets folder (`sounds/beep.wav`); `.wav`.
    std::string path;
    // Linear, 0 to max_sound_volume.
    float volume = 1.0F;
    bool looping = false;
    SoundKind kind = SoundKind::Effect;

    [[nodiscard]] static SoundPlayback effect(std::string path) {
        return SoundPlayback{.path = std::move(path), .volume = 1.0F, .looping = false, .kind = SoundKind::Effect};
    }
    [[nodiscard]] static SoundPlayback music(std::string path) {
        return SoundPlayback{.path = std::move(path), .volume = 1.0F, .looping = true, .kind = SoundKind::Music};
    }
    [[nodiscard]] std::expected<void, SoundError> validate() const;
    [[nodiscard]] bool operator==(const SoundPlayback&) const = default;
};

// Where a sound comes from. Also a component: update it as the source moves.
struct SoundPosition {
    coresdk_math::Vec3 position;
    // The distance at which it can no longer be heard (above sound_full_volume_distance).
    float reach = default_sound_reach;

    [[nodiscard]] std::expected<void, SoundError> validate() const;
    [[nodiscard]] bool operator==(const SoundPosition&) const = default;
};

// Where the listener is and which way is its right (a unit vector).
struct SoundListener {
    coresdk_math::Vec3 position;
    coresdk_math::Vec3 right{1.0F, 0.0F, 0.0F};
};

// How a positional sound reaches the listener.
struct SoundMix {
    // Volume factor from distance, 0 to 1.
    float gain = 1.0F;
    // -1 fully left, 0 ahead, behind or at the listener, 1 fully right.
    float pan = 0.0F;
};

// The distance and direction rule (pure). Gain falls with the square of the remaining part of the way from
// sound_full_volume_distance to the reach.
[[nodiscard]] SoundMix spatial_mix(const SoundListener& listener, const SoundPosition& source);

// One sound to play once (see the top of this file).
struct SoundEvent {
    std::string id;
    std::string path;
    float volume = 1.0F;
    // Empty: heard the same everywhere (the player's own interface sounds).
    std::optional<SoundPosition> at;
    EffectTime time = EffectTime::Present;
};

// Sounds asked for since the engine last took them. A resource.
struct SoundEvents {
    std::vector<SoundEvent> requests;

    void play(SoundEvent event) {
        requests.push_back(std::move(event));
    }
};

// The resources sound events need (SoundEvents, NetViewTick, NetSimulatedTick), so a module or its tests can call
// `play` without the audio engine. Idempotent.
void add_sound_contract(App& app);

}  // namespace retreat::engine_api
