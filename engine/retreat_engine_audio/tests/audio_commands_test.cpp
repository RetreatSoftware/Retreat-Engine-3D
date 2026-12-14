// The audio commands on an app with a fake asset source and no sound device: the scripts' view of playback, sound
// events through replays, and the exact texts of `audio.status` and `assert.audio_mix`.
#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/game_camera.hpp"
#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_audio/audio.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_core/platform_traits.hpp"
#include "retreat_engine_core/script_driver.hpp"
#include "wav_bytes.hpp"

namespace retreat::engine_audio {
namespace {

using engine_api::TickKind;

// Files in memory. With `held`, a load has no result until `release()`.
class FakeAssets : public engine_core::AssetSource {
public:
    [[nodiscard]] std::shared_ptr<engine_core::AssetLoad> load(const engine_core::AssetLocation& location) override {
        auto pending = std::make_shared<engine_core::AssetLoad>();
        ++loads;
        waiting_.emplace_back(location.path, pending);
        if (!held) {
            release();
        }
        return pending;
    }

    void release() {
        for (const auto& [path, pending] : waiting_) {
            if (const auto file = files.find(path); file != files.end()) {
                pending->result = file->second;
            } else {
                pending->result = std::unexpected(engine_core::AssetError{
                    .code = engine_core::AssetErrorCode::ReadFailed, .message = "no file `" + path + "`"});
            }
        }
        waiting_.clear();
    }

    std::map<std::string, std::vector<std::byte>> files;
    bool held = false;
    std::uint32_t loads = 0;

private:
    std::vector<std::pair<std::string, std::shared_ptr<engine_core::AssetLoad>>> waiting_;
};

// beep.wav is 16 fixed ticks long (as the sandbox's), tone.wav 64.
struct AudioApp {
    explicit AudioApp(std::string_view script = {}) {
        engine_core::install_engine_commands(app, 0);
        app.world().resource<engine_core::EngineLog>().echo_to_stderr = false;
        install_audio(app, true);
        auto source = std::make_unique<FakeAssets>();
        source->files["sounds/beep.wav"] = testing::wav_bytes(12'000);
        source->files["sounds/tone.wav"] = testing::wav_bytes(48'000);
        source->files["sounds/junk.wav"] = std::vector<std::byte>(32, std::byte{7});
        assets = source.get();
        app.world().resource<engine_core::Assets>().source = std::move(source);
        if (!script.empty()) {
            engine_core::install_command_script(app, engine_core::CommandScript::from_text("t.cmds", script));
        }
    }

    engine_core::ScriptRunSummary run() {
        const auto summary = engine_core::run_script_headless(app, 2'000);
        EXPECT_TRUE(summary.has_value());
        return summary.value_or(engine_core::ScriptRunSummary{});
    }

    void command(std::string_view line) {
        const auto result = engine_api::run_command_line(app.world(), line);
        EXPECT_TRUE(result.has_value()) << line << ": " << (result ? "" : result.error().message);
    }

    [[nodiscard]] std::string command_error(std::string_view line) {
        const auto result = engine_api::run_command_line(app.world(), line);
        return result ? std::string("(no error)") : result.error().message;
    }

    [[nodiscard]] std::uint64_t played() {
        return app.world().resource<SoundEventLog>().played;
    }

    [[nodiscard]] bool logged(std::string_view text) {
        for (const std::string& line : app.world().resource<engine_core::EngineLog>().lines) {
            if (line.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    engine_api::App app;
    FakeAssets* assets = nullptr;
};

void expect_passed(std::string_view script) {
    AudioApp audio(script);
    const auto summary = audio.run();
    EXPECT_EQ(summary.outcome, engine_core::ScriptProgress::Kind::Passed) << summary.failure;
}

std::string failure_of(std::string_view script) {
    AudioApp audio(script);
    return audio.run().failure;
}

TEST(AudioCommands, a_one_shot_is_playing_for_exactly_the_length_of_its_file) {
    // Line 1 runs on tick 1 (k). `wait 13` on tick 2 puts the next line on tick 16 = k+15, then k+16.
    expect_passed(
        "audio.play click sounds/beep.wav 0.5 once\n"
        "wait 13\n"
        "assert.audio_playing click\n"
        "assert.audio_not_playing click\n"
        "quit\n");
}

TEST(AudioCommands, new_music_replaces_the_old_and_stop_all_stops_everything) {
    expect_passed(
        "audio.music theme sounds/tone.wav 0.2\n"
        "audio.play hum sounds/tone.wav 0.2 loop\n"
        "audio.volume theme 0.1\n"
        "assert.audio_volume theme 0.1\n"
        "wait 100\n"
        "assert.audio_playing theme\n"
        "assert.audio_playing hum\n"
        "audio.music theme2 sounds/beep.wav 0.2\n"
        "wait 1\n"
        "assert.audio_not_playing theme\n"
        "assert.audio_playing theme2\n"
        "assert.audio_playing hum\n"
        "audio.stop hum\n"
        "assert.audio_not_playing hum\n"
        "audio.stop_all\n"
        "assert.audio_not_playing theme2\n"
        "assert.audio_output silent\n"
        "quit\n");
}

TEST(AudioCommands, errors_name_the_problem) {
    EXPECT_NE(failure_of("audio.play a sounds/missing.wav 1 once\nquit\n").find("sound `a` could not load its file"),
              std::string::npos);
    EXPECT_NE(failure_of("audio.play a sounds/junk.wav 1 once\nquit\n").find("sounds/junk.wav"), std::string::npos);
    AudioApp audio;
    engine_core::AppRunner runner(audio.app);
    ASSERT_TRUE(runner.start());
    EXPECT_NE(audio.command_error("audio.play a sounds/beep.wav 1 twice").find("must be `once` or `loop`"),
              std::string::npos);
    EXPECT_NE(audio.command_error("audio.play a sounds/beep.ogg 1 once").find("ogg"), std::string::npos);
    EXPECT_NE(audio.command_error("audio.play a ../beep.wav 1 once").find(".."), std::string::npos);
    EXPECT_NE(audio.command_error("audio.stop nothing").find("nothing"), std::string::npos);
    EXPECT_NE(audio.command_error("assert.audio_playing x").find("sounds playing: (none)"), std::string::npos);
    EXPECT_NE(audio.command_error("assert.audio_events 2").find("0 sound events were played, expected 2"),
              std::string::npos);
}

TEST(AudioCommands, a_script_waits_for_a_loading_file_and_no_tick_runs_meanwhile) {
    AudioApp audio("audio.play click sounds/beep.wav 1 once\nassert.audio_playing click\nquit\n");
    audio.assets->held = true;
    engine_core::AppRunner runner(audio.app);
    ASSERT_TRUE(runner.start());
    runner.set_mode(engine_core::TimeMode::OneTickPerUpdate);
    runner.set_first_update_runs_no_tick(true);
    for (int update = 0; update < 10; ++update) {
        runner.update(0);
    }
    EXPECT_EQ(audio.app.world().resource<engine_api::FixedTime>().tick(), 1U);
    audio.assets->release();
    for (int update = 0; update < 10; ++update) {
        runner.update(0);
    }
    EXPECT_FALSE(audio.app.world().resource<engine_core::PendingCommandWork>().is_busy());
    EXPECT_GT(audio.app.world().resource<engine_api::FixedTime>().tick(), 1U);
}

TEST(AudioCommands, a_file_is_loaded_once) {
    AudioApp audio(
        "audio.play a sounds/beep.wav 1 once\n"
        "audio.play b sounds/beep.wav 1 once\n"
        "quit\n");
    static_cast<void>(audio.run());
    EXPECT_EQ(audio.assets->loads, 1U);
}

TEST(AudioCommands, a_replayed_tick_does_not_play_a_sound_again_and_old_ids_are_forgotten) {
    AudioApp audio;
    engine_core::AppRunner runner(audio.app);
    ASSERT_TRUE(runner.start());
    const auto request = [&audio](TickKind kind) {
        audio.command("audio.event shot sounds/beep.wav 1 0 0 0 50");
        audio.app.run_fixed_tick(kind);
    };
    request(TickKind::Live);
    EXPECT_EQ(audio.played(), 1U);
    request(TickKind::Replay);
    request(TickKind::Live);
    EXPECT_EQ(audio.played(), 1U);
    // Replayed ticks do not age the id.
    for (std::uint64_t tick = 0; tick <= engine_api::effect_memory_ticks; ++tick) {
        audio.app.run_fixed_tick(TickKind::Replay);
    }
    request(TickKind::Live);
    EXPECT_EQ(audio.played(), 1U);
    // Catch-up ticks are new ticks: they do.
    for (std::uint64_t tick = 0; tick <= engine_api::effect_memory_ticks; ++tick) {
        audio.app.run_fixed_tick(TickKind::CatchUp);
    }
    request(TickKind::Live);
    EXPECT_EQ(audio.played(), 2U);
}

TEST(AudioCommands, a_sound_for_the_view_of_the_past_waits_for_it) {
    AudioApp audio;
    engine_core::AppRunner runner(audio.app);
    ASSERT_TRUE(runner.start());
    engine_api::World& world = audio.app.world();
    world.resource<engine_api::NetSimulatedTick>().tick = 10;
    world.resource<engine_api::NetViewTick>().view = 5.0;
    world.resource<engine_api::SoundEvents>().play(
        {.id = "boom", .path = "sounds/beep.wav", .at = std::nullopt, .time = engine_api::EffectTime::RemoteView});
    audio.app.run_fixed_tick(TickKind::Live);
    EXPECT_EQ(audio.played(), 0U);
    world.resource<engine_api::NetViewTick>().view = 10.0;
    audio.app.run_fixed_tick(TickKind::Live);
    EXPECT_EQ(audio.played(), 1U);
}

TEST(AudioCommands, status_and_mix_texts) {
    AudioApp audio(
        "audio.status\n"
        "audio.music theme2 sounds/beep.wav 0.2\n"
        "audio.status\n"
        "audio.event boom sounds/tone.wav 0.2 8 2 10 50\n"
        "wait 2\n"
        "assert.audio_played sounds/tone.wav 1\n"
        "assert.audio_mix sound/boom 0.5 0\n"
        "quit\n");
    // Heard from the camera: at (0, 2, 10), its right is +X.
    auto& world = audio.app.world();
    const auto camera = world.spawn_named("camera");
    ASSERT_TRUE(camera);
    world.add<engine_api::GameCamera>(*camera,
                                      engine_api::GameCamera::looking_at({0.0F, 2.0F, 10.0F}, {0.0F, 2.0F, 0.0F}));
    const auto summary = audio.run();
    EXPECT_NE(summary.failure.find("`sound/boom` has gain 0.834 and pan 1.000, expected 0.5 and 0"), std::string::npos)
        << summary.failure;
    if constexpr (!engine_core::platform_is_web) {
        EXPECT_TRUE(audio.logged("audio: native output"));
    }
    EXPECT_TRUE(
        audio.logged("audio: output is muted (a script or --headless is running); logical state is unchanged; pass "
                     "--sound (browser: ?sound=1) to hear it"));
    EXPECT_TRUE(audio.logged("audio: no sounds playing"));
    EXPECT_TRUE(audio.logged("sound `theme2`: sounds/beep.wav (Music, volume 0.2, loop)"));
}

}  // namespace
}  // namespace retreat::engine_audio
