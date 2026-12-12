#include <algorithm>
#include <cmath>
#include <vector>

#include "audio_internal.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/number_text.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_core/platform_traits.hpp"

namespace retreat::engine_audio {

using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::display_fixed;
using engine_api::display_number;
using engine_api::Entity;
using engine_api::SoundKind;
using engine_api::SoundPlayback;
using engine_api::SoundPosition;
using engine_api::World;

namespace {

// How far `assert.audio_volume` and `assert.audio_mix` let a value differ.
constexpr float volume_tolerance = 1.0e-4F;
constexpr float mix_tolerance = 0.02F;

// Reads argument `index` into `out`; false with `error` set.
template <class T>
bool read(const CommandArgs& args, std::size_t index, std::string_view name, T& out, CommandError& error) {
    auto value = args.parse<T>(index, name);
    if (!value) {
        error = value.error();
        return false;
    }
    out = *std::move(value);
    return true;
}

bool read_volume(const CommandArgs& args, std::size_t index, float& out, CommandError& error) {
    if (!read(args, index, "volume", out, error)) {
        return false;
    }
    SoundPlayback probe = SoundPlayback::effect("x.wav");
    probe.volume = out;
    if (const auto valid = probe.validate(); !valid) {
        error = args.failure(valid.error().message);
        return false;
    }
    return true;
}

// Spawns a sound entity named `name` and makes the script wait for its file.
CommandResult spawn_sound(World& world, const CommandArgs& args, const std::string& name, SoundPlayback sound) {
    if (const auto free = engine_api::ensure_name_is_free_for_command(world, args, name); !free) {
        return std::unexpected(free.error());
    }
    if (const auto valid = sound.validate(); !valid) {
        return std::unexpected(args.failure(valid.error().message));
    }
    auto clip = request_clip(world, sound.path);
    if (!clip) {
        return std::unexpected(args.failure(clip.error().message));
    }
    const auto entity = world.spawn_named(name);
    if (!entity) {
        return std::unexpected(args.failure(entity.error().message));
    }
    world.add<SoundPlayback>(*entity, std::move(sound));
    world.add<HeldByScript>(*entity);
    world.resource<engine_core::PendingCommandWork>().start();
    world.resource<AudioState>().script_waits.push_back(SoundScriptWait{.name = name, .clip = std::move(*clip)});
    return CommandOutcome::proceed();
}

CommandResult play_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    std::string name;
    std::string path;
    std::string mode;
    float volume = 0.0F;
    CommandError error;
    if (!read(args, 0, "name", name, error) || !read(args, 1, "path", path, error) ||
        !read_volume(args, 2, volume, error) || !read(args, 3, "once|loop", mode, error)) {
        return std::unexpected(error);
    }
    if (mode != "once" && mode != "loop") {
        return std::unexpected(args.failure("<once|loop> must be `once` or `loop`, got `" + mode + "`"));
    }
    SoundPlayback sound = SoundPlayback::effect(path);
    sound.volume = volume;
    sound.looping = mode == "loop";
    return spawn_sound(world, args, name, std::move(sound));
}

CommandResult music_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    std::string name;
    std::string path;
    float volume = 0.0F;
    CommandError error;
    if (!read(args, 0, "name", name, error) || !read(args, 1, "path", path, error) ||
        !read_volume(args, 2, volume, error)) {
        return std::unexpected(error);
    }
    SoundPlayback sound = SoundPlayback::music(path);
    sound.volume = volume;
    return spawn_sound(world, args, name, std::move(sound));
}

// The entity named by argument 0 (read into `name`) if it is a sound.
std::expected<Entity, CommandError> sound_entity(World& world, const CommandArgs& args, std::string& name) {
    CommandError error;
    if (!read(args, 0, "name", name, error)) {
        return std::unexpected(error);
    }
    auto entity = engine_api::find_unique_entity_by_name(world, args, name);
    if (entity && !world.has<SoundPlayback>(*entity)) {
        return std::unexpected(args.failure("`" + name +
                                            "` is not playing a sound (no entity with that name has a SoundPlayback); "
                                            "run `audio.status` to list the sounds"));
    }
    return entity;
}

CommandResult stop_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    std::string name;
    const auto entity = sound_entity(world, args, name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    world.despawn(*entity);
    return CommandOutcome::proceed();
}

CommandResult stop_all_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    std::vector<Entity> sounds;
    world.for_each_unordered<SoundPlayback>(
        [&sounds](Entity entity, const SoundPlayback&) { sounds.push_back(entity); });
    for (const Entity entity : sounds) {
        world.despawn(entity);
    }
    return CommandOutcome::proceed();
}

CommandResult volume_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    float volume = 0.0F;
    CommandError error;
    if (!read_volume(args, 1, volume, error)) {
        return std::unexpected(error);
    }
    std::string name;
    const auto entity = sound_entity(world, args, name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    world.get<SoundPlayback>(*entity).volume = volume;
    return CommandOutcome::proceed();
}

// The names of every playing sound (in name order) and their status lines (sorted).
struct Playing {
    std::vector<std::string> names;
    std::vector<std::string> lines;
};

Playing playing_sounds(World& world) {
    Playing playing;
    world.for_each_named_in_name_order<SoundPlayback>([&](Entity entity, const SoundPlayback& sound) {
        const std::string name(world.name_of(entity).value_or(""));
        playing.names.push_back(name);
        playing.lines.push_back("sound `" + name + "`: " + sound.path + " (" +
                                (sound.kind == SoundKind::Music ? "Music" : "Effect") + ", volume " +
                                display_number(sound.volume) + ", " + (sound.looping ? "loop" : "once") + ")");
    });
    std::ranges::sort(playing.lines);
    return playing;
}

CommandResult status_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    engine_core::log_info(world, engine_core::platform_is_web
                                     ? "audio: the browser keeps sound silent until the first click or key press on "
                                       "the page"
                                     : "audio: native output");
    const auto& audio = world.resource<const AudioState>();
    if (audio.muted) {
        engine_core::log_info(world,
                              "audio: output is muted (a script or --headless is running); logical state is "
                              "unchanged; pass --sound (browser: ?sound=1) to hear it");
    }
    if (!audio.output->warning().empty()) {
        engine_core::log_info(world, "audio: " + audio.output->warning());
    }
    const Playing playing = playing_sounds(world);
    if (playing.lines.empty()) {
        engine_core::log_info(world, "audio: no sounds playing");
    }
    for (const std::string& line : playing.lines) {
        engine_core::log_info(world, line);
    }
    return CommandOutcome::proceed();
}

// `assert.audio_playing` and `assert.audio_not_playing`.
CommandResult assert_playing(World& world, const CommandArgs& args, bool expected) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    std::string name;
    CommandError error;
    if (!read(args, 0, "name", name, error)) {
        return std::unexpected(error);
    }
    const Playing playing = playing_sounds(world);
    const bool found = std::ranges::find(playing.names, name) != playing.names.end();
    if (found == expected) {
        return CommandOutcome::proceed();
    }
    if (!expected) {
        return std::unexpected(args.failure("sound `" + name + "` is still playing"));
    }
    std::string names;
    for (const std::string& other : playing.names) {
        names += (names.empty() ? "" : ", ") + other;
    }
    return std::unexpected(args.failure("no sound named `" + name +
                                        "` is playing (it may have finished, or never started); sounds playing: " +
                                        (names.empty() ? "(none)" : names)));
}

CommandResult assert_playing_command(World& world, const CommandArgs& args) {
    return assert_playing(world, args, true);
}

CommandResult assert_not_playing_command(World& world, const CommandArgs& args) {
    return assert_playing(world, args, false);
}

CommandResult assert_volume_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    float expected = 0.0F;
    CommandError error;
    if (!read(args, 1, "volume", expected, error)) {
        return std::unexpected(error);
    }
    std::string name;
    const auto entity = sound_entity(world, args, name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    const float actual = world.get<SoundPlayback>(*entity).volume;
    if (std::abs(actual - expected) <= volume_tolerance) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("sound `" + name + "` has volume " + display_number(actual) + ", expected " +
                                        display_number(expected) + " (tolerance " + display_number(volume_tolerance) +
                                        ")"));
}

CommandResult event_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(7); !count) {
        return std::unexpected(count.error());
    }
    engine_api::SoundEvent event;
    SoundPosition at;
    CommandError error;
    if (!read(args, 3, "x", at.position.x, error) || !read(args, 4, "y", at.position.y, error) ||
        !read(args, 5, "z", at.position.z, error) || !read(args, 6, "reach", at.reach, error) ||
        !read(args, 0, "id", event.id, error) || !read(args, 1, "path", event.path, error) ||
        !read(args, 2, "volume", event.volume, error)) {
        return std::unexpected(error);
    }
    SoundPlayback sound = SoundPlayback::effect(event.path);
    sound.volume = event.volume;
    auto valid = sound.validate();
    if (valid) {
        valid = at.validate();
    }
    if (!valid) {
        return std::unexpected(args.failure(valid.error().message));
    }
    event.at = at;
    world.resource<engine_api::SoundEvents>().play(std::move(event));
    return CommandOutcome::proceed();
}

CommandResult assert_events_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    std::uint64_t expected = 0;
    CommandError error;
    if (!read(args, 0, "count", expected, error)) {
        return std::unexpected(error);
    }
    const std::uint64_t played = world.resource<const SoundEventLog>().played;
    if (played == expected) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(
        args.failure(std::to_string(played) + " sound events were played, expected " + std::to_string(expected)));
}

CommandResult assert_played_command(World& world, const CommandArgs& args) {
    const std::size_t count = args.rest(0).size();
    if (count < 1 || count > 2) {
        return std::unexpected(args.failure("expected a sound file and an optional count"));
    }
    std::string path;
    std::uint64_t expected = 0;
    CommandError error;
    if (!read(args, 0, "path", path, error) || (count == 2 && !read(args, 1, "count", expected, error))) {
        return std::unexpected(error);
    }
    const auto& log = world.resource<const SoundEventLog>();
    const auto found = log.played_by_path.find(path);
    const std::uint64_t played = found == log.played_by_path.end() ? 0 : found->second;
    if (count == 2 ? played == expected : played > 0) {
        return CommandOutcome::proceed();
    }
    std::string heard;
    for (const auto& [file, times] : log.played_by_path) {
        heard += (heard.empty() ? "" : ", ") + file + " x" + std::to_string(times);
    }
    return std::unexpected(args.failure("`" + path + "` was heard " + std::to_string(played) + " times, expected " +
                                        (count == 2 ? std::to_string(expected) : std::string("at least once")) +
                                        "; heard so far: " + (heard.empty() ? "nothing" : heard)));
}

CommandResult assert_mix_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    std::string name;
    float gain = 0.0F;
    float pan = 0.0F;
    CommandError error;
    if (!read(args, 0, "name", name, error) || !read(args, 1, "gain", gain, error) ||
        !read(args, 2, "pan", pan, error)) {
        return std::unexpected(error);
    }
    const auto entity = world.find_by_name(name);
    const SoundPosition* source = entity ? world.try_get<SoundPosition>(*entity) : nullptr;
    if (source == nullptr) {
        return std::unexpected(args.failure("no positional sound `" + name + "` is playing"));
    }
    const engine_api::SoundMix mix = mix_for(world.resource<const AudioState>().listener, *source);
    if (std::abs(mix.gain - gain) <= mix_tolerance && std::abs(mix.pan - pan) <= mix_tolerance) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("`" + name + "` has gain " + display_fixed(mix.gain, 3) + " and pan " +
                                        display_fixed(mix.pan, 3) + ", expected " + display_number(gain) + " and " +
                                        display_number(pan)));
}

CommandResult listener_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(6); !count) {
        return std::unexpected(count.error());
    }
    engine_api::SoundListener listener;
    CommandError error;
    if (!read(args, 0, "x", listener.position.x, error) || !read(args, 1, "y", listener.position.y, error) ||
        !read(args, 2, "z", listener.position.z, error) || !read(args, 3, "right_x", listener.right.x, error) ||
        !read(args, 4, "right_y", listener.right.y, error) || !read(args, 5, "right_z", listener.right.z, error)) {
        return std::unexpected(error);
    }
    listener.right = coresdk_math::normalize_or(listener.right, coresdk_math::Vec3{1.0F, 0.0F, 0.0F});
    world.resource<AudioState>().listener = listener;
    return CommandOutcome::proceed();
}

CommandResult assert_output_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    std::string expected;
    CommandError error;
    if (!read(args, 0, "device|silent", expected, error)) {
        return std::unexpected(error);
    }
    if (expected != "device" && expected != "silent") {
        return std::unexpected(args.failure("<device|silent> must be `device` or `silent`, got `" + expected + "`"));
    }
    const auto& audio = world.resource<const AudioState>();
    const std::string actual = audio.output->has_device() ? "device" : "silent";
    if (actual == expected) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("the audio output is " + actual + ", expected " + expected +
                                        (audio.output->warning().empty() ? "" : ": " + audio.output->warning())));
}

void install_once(engine_api::App& app, bool muted) {
    engine_api::add_sound_contract(app);
    engine_api::World& world = app.world();
    world.init_resource<engine_core::Assets>();
    world.init_resource<SoundEventLog>();
    auto& audio = world.init_resource<AudioState>();
    audio.muted = muted;
    audio.output = AudioOutput::open(muted);
    if (!audio.output->warning().empty()) {
        engine_core::log_error(world, "audio: " + audio.output->warning());
    }
    install_audio_commands(app);
    install_audio_systems(app);
}

}  // namespace

void install_audio_commands(engine_api::App& app) {
    using engine_api::register_command;
    register_command(app, "audio.play", "audio.play <name> <path> <volume> <once|loop>", &play_command);
    register_command(app, "audio.music", "audio.music <name> <path> <volume>", &music_command);
    register_command(app, "audio.stop", "audio.stop <name>", &stop_command);
    register_command(app, "audio.stop_all", "audio.stop_all", &stop_all_command);
    register_command(app, "audio.volume", "audio.volume <name> <volume>", &volume_command);
    register_command(app, "audio.status", "audio.status", &status_command);
    register_command(app, "audio.event", "audio.event <id> <path> <volume> <x> <y> <z> <reach>", &event_command);
    register_command(app, "audio.listener", "audio.listener <x> <y> <z> <right_x> <right_y> <right_z>",
                     &listener_command);
    register_command(app, "assert.audio_playing", "assert.audio_playing <name>", &assert_playing_command);
    register_command(app, "assert.audio_not_playing", "assert.audio_not_playing <name>", &assert_not_playing_command);
    register_command(app, "assert.audio_volume", "assert.audio_volume <name> <volume>", &assert_volume_command);
    register_command(app, "assert.audio_events", "assert.audio_events <count>", &assert_events_command);
    register_command(app, "assert.audio_played", "assert.audio_played <path> [count]", &assert_played_command);
    register_command(app, "assert.audio_mix", "assert.audio_mix <name> <gain> <pan>", &assert_mix_command);
    register_command(app, "assert.audio_output", "assert.audio_output <device|silent>", &assert_output_command);
}

void install_audio(engine_api::App& app, bool muted) {
    app.install("engine.audio", &install_once, muted);
}

}  // namespace retreat::engine_audio
