// Shared by the audio systems and commands.
#pragma once

#include <expected>
#include <string>

#include "retreat_engine_api/world.hpp"
#include "retreat_engine_audio/audio.hpp"

namespace retreat::engine_audio {

// Marks a sound that an `audio.play` or `audio.music` command waits for: the command reports its load failure.
struct HeldByScript {};

// The cached clip of `path`, starting its load on the first request. The error is why the path is not allowed.
[[nodiscard]] std::expected<std::shared_ptr<SoundClip>, engine_core::AssetError> request_clip(engine_api::World& world,
                                                                                              const std::string& path);

/// Where sounds are heard from: the active camera, or nothing without one.
[[nodiscard]] std::optional<engine_api::SoundListener> current_listener(engine_api::World& world);

[[nodiscard]] engine_api::SoundMix mix_for(const std::optional<engine_api::SoundListener>& listener,
                                           const engine_api::SoundPosition& source);

void install_audio_systems(engine_api::App& app);
void install_audio_commands(engine_api::App& app);

}  // namespace retreat::engine_audio
