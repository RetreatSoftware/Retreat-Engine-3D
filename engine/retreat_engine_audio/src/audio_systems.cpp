#include <algorithm>
#include <array>
#include <utility>
#include <vector>

#include "audio_internal.hpp"
#include "retreat_engine_api/game_camera.hpp"
#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_core/platform_traits.hpp"

namespace retreat::engine_audio {

using engine_api::Entity;
using engine_api::FixedTime;
using engine_api::SoundKind;
using engine_api::SoundPlayback;
using engine_api::SoundPosition;
using engine_api::World;

namespace {

void report_failure(World& world, const std::string& message) {
    engine_core::log_error(world, message);
    engine_core::fail_running_script(world, message);
}

std::string load_failure_message(std::string_view name, const std::string& error) {
    return "sound `" + std::string(name) +
           "` could not load its file (relative paths start in the app's assets folder): " + error;
}

// Ends one-shot sounds whose length has passed on the fixed clock. Runs before the script line of the tick.
void end_finished_sounds(World& world) {
    const engine_api::DurationNs now = world.resource<const FixedTime>().elapsed_ns();
    world.for_each_named_in_name_order<SoundPlayback, SoundState>(
        [&world, now](Entity entity, const SoundPlayback& sound, const SoundState& state) {
            if (state.clip->bytes != nullptr &&
                sound_has_ended(state.started_at, now, state.clip->length_ns, sound.looping)) {
                world.despawn(entity);
            }
        });
}

// Gives every new SoundPlayback its SoundState. New music stops the music that was playing before this frame.
void start_sounds(World& world) {
    std::vector<Entity> new_sounds;
    std::vector<Entity> playing_music;
    world.for_each_named_in_name_order<SoundPlayback>([&](Entity entity, const SoundPlayback& sound) {
        if (!world.has<SoundState>(entity)) {
            new_sounds.push_back(entity);
        } else if (sound.kind == SoundKind::Music) {
            playing_music.push_back(entity);
        }
    });
    const engine_api::DurationNs now = world.resource<const FixedTime>().elapsed_ns();
    for (const Entity entity : new_sounds) {
        const SoundPlayback sound = world.get<SoundPlayback>(entity);
        const std::string name(world.name_of(entity).value_or(""));
        auto checked = sound.validate();
        if (const auto* position = world.try_get<SoundPosition>(entity); checked && position != nullptr) {
            checked = position->validate();
        }
        std::expected<std::shared_ptr<SoundClip>, std::string> clip =
            checked ? request_clip(world, sound.path).transform_error([](const auto& error) { return error.message; })
                    : std::unexpected(checked.error().message);
        if (!clip) {
            report_failure(world, "sound `" + name + "`: " + clip.error());
            world.despawn(entity);
            continue;
        }
        if (sound.kind == SoundKind::Music) {
            for (const Entity other : playing_music) {
                world.despawn(other);
            }
        }
        const std::uint64_t voice = world.resource<AudioState>().next_voice++;
        world.add<SoundState>(entity, SoundState{.voice = voice, .started_at = now, .clip = std::move(*clip)});
    }
}

// Turns a finished load into bytes and a length, or an error.
void decode(SoundClip& clip) {
    auto& result = *clip.load->result;
    if (!result) {
        clip.error = result.error().message;
    } else if (const auto length = wav_length(*result); !length) {
        clip.error = "`" + clip.path + "`: " + length.error().message;
    } else {
        clip.length_ns = *length;
        clip.bytes = std::make_shared<const std::vector<std::byte>>(std::move(*result));
    }
    clip.load.reset();
}

// Decodes what has arrived, releases the script commands waiting for it and drops sounds whose file failed.
void measure_sounds(World& world) {
    auto& audio = world.resource<AudioState>();
    for (auto& [path, clip] : audio.clips) {
        if (!clip->is_settled() && clip->load->result.has_value()) {
            decode(*clip);
        }
    }
    auto& pending = world.resource<engine_core::PendingCommandWork>();
    std::erase_if(audio.script_waits, [&pending](const SoundScriptWait& wait) {
        if (!wait.clip->is_settled()) {
            return false;
        }
        if (wait.clip->error) {
            pending.fail(load_failure_message(wait.name, *wait.clip->error));
        } else {
            pending.finish();
        }
        return true;
    });
    std::erase_if(audio.clips, [](const auto& entry) { return entry.second->error.has_value(); });
    world.for_each_named_in_name_order<SoundState>([&world](Entity entity, const SoundState& state) {
        if (!state.clip->error) {
            return;
        }
        if (!world.has<HeldByScript>(entity)) {
            report_failure(world, load_failure_message(world.name_of(entity).value_or(""), *state.clip->error));
        }
        world.despawn(entity);
    });
}

// Makes the voices match the sound entities: starts, stops and sets the speaker levels.
void apply_mix(World& world) {
    auto& audio = world.resource<AudioState>();
    std::vector<std::uint64_t> live;
    const std::optional<engine_api::SoundListener> listener = current_listener(world);
    world.for_each_named_in_name_order<SoundPlayback, SoundState>([&](Entity entity, const SoundPlayback& sound,
                                                                      const SoundState& state) {
        live.push_back(state.voice);
        if (state.clip->bytes == nullptr) {
            return;
        }
        const auto* position = world.try_get<SoundPosition>(entity);
        const SpeakerGains gains = position != nullptr ? speaker_gains(mix_for(listener, *position), sound.volume)
                                                       : SpeakerGains{.left = sound.volume, .right = sound.volume};
        if (audio.output->is_started(state.voice)) {
            audio.output->set_gains(state.voice, gains);
            return;
        }
        const VoiceShape shape{.looping = sound.looping, .mono = position != nullptr};
        if (const auto started = audio.output->start(state.voice, state.clip->bytes, shape, gains); !started) {
            report_failure(
                world, "sound `" + std::string(world.name_of(entity).value_or("")) + "`: " + started.error().message);
            world.despawn(entity);
        }
    });
    std::ranges::sort(live);
    for (const std::uint64_t voice : audio.output->keys()) {
        if (!std::ranges::binary_search(live, voice)) {
            audio.output->stop(voice);
        }
    }
}

void take_sound_requests(World& world) {
    auto& events = world.resource<engine_api::SoundEvents>();
    const std::uint64_t tick = world.resource<const engine_api::NetSimulatedTick>().tick;
    auto& log = world.resource<SoundEventLog>();
    for (engine_api::SoundEvent& event : std::exchange(events.requests, {})) {
        const std::string id = event.id;
        const engine_api::EffectTime time = event.time;
        log.queue.add(id, time, tick, std::move(event));
    }
}

void start_due_sounds(World& world) {
    auto& log = world.resource<SoundEventLog>();
    if (world.resource<const engine_api::TickContext>().kind != engine_api::TickKind::Replay) {
        log.queue.live_tick();
    }
    for (engine_api::SoundEvent& event : log.queue.take_due(world.resource<const engine_api::NetViewTick>().view)) {
        ++log.played;
        ++log.played_by_path[event.path];
        // Not spawn_named: once an id is forgotten it may repeat while its old sound still loops.
        const Entity entity = world.spawn();
        if (const auto named = world.set_name(entity, std::string(sound_event_name_prefix) + event.id); !named) {
            report_failure(world, "sound event: " + named.error().message);
        }
        SoundPlayback sound = SoundPlayback::effect(std::move(event.path));
        sound.volume = event.volume;
        world.add<SoundPlayback>(entity, std::move(sound));
        if (event.at) {
            world.add<SoundPosition>(entity, *event.at);
        }
    }
}

}  // namespace

std::expected<std::shared_ptr<SoundClip>, engine_core::AssetError> request_clip(World& world, const std::string& path) {
    constexpr std::array<std::string_view, 1> extensions = {sound_file_extension};
    const auto location = engine_core::resolve_asset_location(path, "sound", extensions, !engine_core::platform_is_web);
    if (!location) {
        return std::unexpected(location.error());
    }
    auto& audio = world.resource<AudioState>();
    if (const auto cached = audio.clips.find(location->path); cached != audio.clips.end()) {
        return cached->second;
    }
    auto& assets = world.resource<engine_core::Assets>();
    if (assets.source == nullptr) {
        return std::unexpected(engine_core::AssetError{.code = engine_core::AssetErrorCode::NoSource,
                                                       .message = "this app cannot load files (it has no asset "
                                                                  "source)"});
    }
    auto clip = std::make_shared<SoundClip>();
    clip->path = location->path;
    clip->load = assets.source->load(*location);
    audio.clips.emplace(location->path, clip);
    return clip;
}

std::optional<engine_api::SoundListener> current_listener(engine_api::World& world) {
    const engine_api::ActiveCamera active = engine_api::active_camera(world);
    if (active.camera == nullptr) {
        return std::nullopt;
    }
    const engine_api::GameCamera& camera = *active.camera;
    const coresdk_math::Vec3 right = coresdk_math::cross(camera.target - camera.position, camera.up);
    return engine_api::SoundListener{.position = camera.position,
                                     .right = coresdk_math::normalize_or(right, coresdk_math::Vec3{1.0F, 0.0F, 0.0F})};
}

engine_api::SoundMix mix_for(const std::optional<engine_api::SoundListener>& listener, const SoundPosition& source) {
    // Without a listener a placed sound is heard in full, centered.
    return listener ? engine_api::spatial_mix(*listener, source) : engine_api::SoundMix{.gain = 1.0F, .pan = 0.0F};
}

void install_audio_systems(engine_api::App& app) {
    using engine_api::Schedule;
    using engine_api::system_desc;
    app.add_system(Schedule::FixedUpdate, system_desc("audio.end_finished_sounds", &end_finished_sounds, {},
                                                      {std::string(engine_core::command_script_set)}));
    app.declare_set(Schedule::FixedLast, engine_api::set_desc(std::string(take_sound_requests_set)));
    app.add_system(Schedule::FixedLast, system_desc("audio.take_sound_requests", &take_sound_requests, {}, {},
                                                    {std::string(take_sound_requests_set)}));
    app.add_system(Schedule::FixedLast,
                   system_desc("audio.start_due_sounds", &start_due_sounds, {std::string(take_sound_requests_set)}));
    app.add_system(Schedule::Update, system_desc("audio.start_sounds", &start_sounds));
    app.add_system(Schedule::Update, system_desc("audio.measure_sounds", &measure_sounds, {"audio.start_sounds"}));
    app.add_system(Schedule::Update, system_desc("audio.apply_mix", &apply_mix, {"audio.measure_sounds"}));
}

}  // namespace retreat::engine_audio
