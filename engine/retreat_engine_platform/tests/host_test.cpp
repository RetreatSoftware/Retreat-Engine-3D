// The host without a window: the launch path of every app except SDL and the canvas. Scripts run exactly as
// native `launch` runs them (one tick per frame, first update starts the clock).
#include "host.hpp"

#if !RETREAT_PLATFORM_IS_WEB
#include "fake_device.hpp"
#endif

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "retreat_engine_core/app_exit.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_gpu/gpu_device.hpp"
#include "retreat_engine_platform/platform.hpp"
#include "retreat_engine_platform/render_host.hpp"
#include "retreat_engine_platform/snapshot.hpp"

namespace retreat::engine_platform {
namespace {

using engine_core::ScriptProgress;

struct Finished {
    ScriptProgress progress;
    std::optional<int> exit_code;
    std::string log;
};

Finished run(const std::string& script, std::unique_ptr<engine_gpu::GpuDevice> device = nullptr) {
    engine_core::LaunchOptions options;
    options.commands_file = "test.cmds";
    options.headless = true;
    auto host =
        Host::create(options, ScriptSource{.name = "test.cmds", .text = script}, std::move(device), false, nullptr);
    EXPECT_TRUE(host.has_value()) << (host ? "" : host.error());
    (*host)->app().world().resource<engine_core::EngineLog>().echo_to_stderr = false;
    Finished out;
    for (int frame = 0; frame < 2000; ++frame) {
        (*host)->frame(1'000'000);
        const auto progress = engine_core::script_progress((*host)->app().world());
        if (progress && progress->kind != ScriptProgress::Kind::Running) {
            out.progress = *progress;
            break;
        }
    }
    out.exit_code = (*host)->exit_code();
    for (const std::string& line : (*host)->app().world().resource<engine_core::EngineLog>().lines) {
        out.log += line + "\n";
    }
    return out;
}

TEST(Host, a_script_that_ends_with_quit_passes_and_asks_the_native_app_to_exit_with_zero) {
    const Finished done = run("render.clear_color 0.1 0.2 0.3\nrender.test_cube off\nquit\n");
    EXPECT_EQ(done.progress.kind, ScriptProgress::Kind::Passed) << done.progress.failure;
    EXPECT_EQ(done.exit_code, script_end_exits_app ? std::optional<int>(0) : std::nullopt);
}

TEST(Host, a_failing_line_fails_the_script_with_file_line_and_exit_code_one) {
    const Finished done = run("render.clear_color 2 0 0\nquit\n");
    EXPECT_EQ(done.progress.kind, ScriptProgress::Kind::Failed);
    EXPECT_NE(done.progress.failure.find("test.cmds:1:"), std::string::npos) << done.progress.failure;
    EXPECT_EQ(done.exit_code, script_end_exits_app ? std::optional<int>(1) : std::nullopt);
}

TEST(Host, snapshot_with_no_gpu_fails_and_says_why) {
    const Finished done = run("snapshot a\nquit\n");
    EXPECT_EQ(done.progress.kind, ScriptProgress::Kind::Failed);
    EXPECT_NE(done.progress.failure.find("--no-render"), std::string::npos) << done.progress.failure;
}

TEST(Host, snapshot_with_a_bad_name_fails_before_any_drawing) {
    const Finished done = run("snapshot ../x\nquit\n");
    EXPECT_EQ(done.progress.kind, ScriptProgress::Kind::Failed);
    EXPECT_NE(done.progress.failure.find("letters, digits"), std::string::npos) << done.progress.failure;
}

#if !RETREAT_PLATFORM_IS_WEB
// A device that answers every read-back with a small picture (a real one takes 0.3 s to create; the real read-back is
// the gpu tests'): the snapshot is drawn, read back, encoded and written, and the script held until then.
TEST(Host, a_snapshot_is_written_as_a_png_before_the_next_line_runs) {
    FakeShaderState state;
    auto device = std::make_unique<engine_gpu::GpuDevice>(std::make_unique<FakeShaderBackend>(state));
    const std::filesystem::path file = std::string(snapshot_directory) + "/host_test_snapshot.png";
    std::filesystem::remove(file);
    const Finished done = run("snapshot host_test_snapshot\nassert.entity_exists nobody\n", std::move(device));
    // The second line fails on purpose: it proves the file existed when the first line's wait ended (the line ran).
    EXPECT_EQ(done.progress.kind, ScriptProgress::Kind::Failed);
    EXPECT_NE(done.progress.failure.find("assert.entity_exists"), std::string::npos) << done.progress.failure;
    ASSERT_TRUE(std::filesystem::exists(file)) << done.log;
    // An 8 x 8 grey picture compresses to a few dozen bytes: check the PNG signature, not a size.
    std::ifstream stream(file, std::ios::binary);
    std::string signature(8, '\0');
    stream.read(signature.data(), 8);
    EXPECT_EQ(signature, std::string("\x89PNG\r\n\x1a\n"));
}
#endif

}  // namespace
}  // namespace retreat::engine_platform
