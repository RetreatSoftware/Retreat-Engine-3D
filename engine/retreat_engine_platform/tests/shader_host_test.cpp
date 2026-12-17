// Material shaders on a real device (WARP): `shader.apply` holds the script until the shader is compiled, a broken
// file is reported with its line while the app keeps drawing, and an edited file is drawn without a restart.
#include "shader_host.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include "host.hpp"
#include "material_shader_generated.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/game_camera.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/shapes.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_gpu/gpu_device.hpp"

namespace retreat::engine_platform {
namespace {

constexpr std::string_view magenta =
    "fn material_color(in: VertexOutput) -> vec4<f32> {\n"
    "    return vec4<f32>(1.0, 0.0, 1.0, 1.0);\n"
    "}\n";
constexpr std::string_view green =
    "fn material_color(in: VertexOutput) -> vec4<f32> {\n"
    "    return vec4<f32>(0.0, 1.0, 0.0, 1.0);\n"
    "}\n";
constexpr std::string_view broken =
    "fn material_color(in: VertexOutput) -> vec4<f32> {\n"
    "    return nothing_here;\n"
    "}\n";

// This test process's own folder (sessions and the check queue run these tests at once, so a fixed name in the shared
// temp folder is written by all of them), removed when the process ends.
std::filesystem::path test_folder() {
    static const std::filesystem::path folder = [] {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        static int anchor = 0;
        return std::filesystem::temp_directory_path() / ("retreat_shader_host_test_" + std::to_string(stamp) + "_" +
                                                         std::to_string(std::hash<const void*>{}(&anchor) % 1'000'003));
    }();
    // Registered after `folder` exists, so it runs before `folder` is destroyed.
    static const int cleanup = std::atexit([] {
        std::error_code error;
        std::filesystem::remove_all(test_folder(), error);
    });
    (void)cleanup;
    return folder;
}

void write_shader(std::string_view text) {
    std::filesystem::create_directories(test_folder() / "shaders");
    std::ofstream(test_folder() / "shaders" / "test.wgsl", std::ios::binary) << text;
}

void add_scene(engine_api::App& app) {
    engine_assets::register_shader_material(app, "test",
                                            {.path = "shaders/test.wgsl",
                                             .source = engine_render::material_plain_shader(),
                                             .skinned = engine_render::material_plain_skinned_shader()});
    engine_api::World& world = app.world();
    const auto cube = world.spawn_named("cube");
    const auto camera = world.spawn_named("camera");
    if (!cube || !camera) {
        return;
    }
    world.add<engine_api::Transform>(*cube);
    world.add<engine_assets::MeshRenderer>(
        *cube, engine_assets::MeshRenderer{.mesh = engine_assets::cube_mesh(1.0F),
                                           .material = engine_assets::plain_material(0.5F, 0.5F, 0.5F)});
    world.add<engine_api::GameCamera>(*camera, engine_api::GameCamera{.position = {2.0F, 2.0F, 3.0F}});
}

std::unique_ptr<engine_gpu::GpuDevice> software_device() {
    std::unique_ptr<engine_gpu::GpuDevice> device;
    engine_gpu::create_webgpu_device(
        {.software = true},
        [&device](std::unique_ptr<engine_gpu::GpuDevice> created, const std::string&) { device = std::move(created); });
    return device;
}

std::unique_ptr<Host> host_of(std::optional<ScriptSource> script) {
    engine_core::LaunchOptions options;
    options.headless = true;
    if (script) {
        options.commands_file = script->name;
    }
    auto device = software_device();
    EXPECT_NE(device, nullptr);
    auto host = Host::create(options, std::move(script), std::move(device), false, &add_scene);
    EXPECT_TRUE(host.has_value()) << (host ? "" : host.error());
    (*host)->world().resource<engine_core::EngineLog>().echo_to_stderr = false;
    (*host)->world().insert_resource(engine_assets::AssetFolder{.path = test_folder().string()});
    return std::move(*host);
}

/// Runs frames until `done`, within a minute: compiling takes real time, whatever the frames cost.
template <typename Done>
bool frames_until(Host& host, const Done& done) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (std::chrono::steady_clock::now() < limit) {
        host.frame(1'000'000);
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

engine_core::ScriptProgress run(Host& host) {
    engine_core::ScriptProgress last{};
    frames_until(host, [&host, &last] {
        const auto progress = engine_core::script_progress(host.world());
        if (progress) {
            last = *progress;
        }
        return progress && progress->kind != engine_core::ScriptProgress::Kind::Running;
    });
    return last;
}

std::string log_of(Host& host) {
    std::string log;
    for (const std::string& line : host.world().resource<engine_core::EngineLog>().lines) {
        log += line + "\n";
    }
    return log;
}

/// Runs `line` and the frames until what it started is done.
void do_line(Host& host, const std::string& line) {
    const auto done = engine_api::run_command_line(host.world(), line);
    ASSERT_TRUE(done) << line << ": " << done.error().message;
    EXPECT_TRUE(
        frames_until(host, [&host] { return !host.world().resource<engine_core::PendingCommandWork>().is_busy(); }))
        << line << " never finished";
}

std::string picture(Host& host, const std::string& name) {
    do_line(host, "snapshot " + name);
    std::ifstream in("target/snapshots/cpp/" + name + ".png", std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

TEST(ShaderHost, apply_holds_the_script_until_the_shader_is_compiled) {
    write_shader(magenta);
    const auto host = host_of(ScriptSource{.name = "t.cmds", .text = "shader.apply cube test\nquit\n"});
    const auto progress = run(*host);
    EXPECT_EQ(progress.kind, engine_core::ScriptProgress::Kind::Passed) << progress.failure << log_of(*host);
}

TEST(ShaderHost, a_broken_shader_fails_the_script_naming_the_file_and_line) {
    write_shader(broken);
    const auto host = host_of(ScriptSource{.name = "t.cmds", .text = "shader.apply cube test\nquit\n"});
    const auto progress = run(*host);
    EXPECT_EQ(progress.kind, engine_core::ScriptProgress::Kind::Failed);
    EXPECT_NE(progress.failure.find("shaders/test.wgsl:2:"), std::string::npos) << progress.failure;
    EXPECT_NE(progress.failure.find("fix the file"), std::string::npos) << progress.failure;
    EXPECT_EQ(log_of(*host).find("gpu error"), std::string::npos) << log_of(*host);
}

TEST(ShaderHost, an_edited_shader_is_drawn_and_a_broken_edit_keeps_the_last_good_one) {
    write_shader(magenta);
    const auto host = host_of(std::nullopt);
    host->frame(0);
    do_line(*host, "shader.apply cube test");
    const std::string first = picture(*host, "shader_host_first");
    ASSERT_FALSE(first.empty());

    write_shader(green);
    std::string second = first;
    frames_until(*host, [&] {
        second = picture(*host, "shader_host_second");
        return second != first;
    });
    EXPECT_TRUE(second != first) << log_of(*host);

    write_shader(broken);
    frames_until(*host, [&host] { return log_of(*host).find("shaders/test.wgsl:2:") != std::string::npos; });
    EXPECT_NE(log_of(*host).find("shaders/test.wgsl:2:"), std::string::npos) << log_of(*host);
    EXPECT_TRUE(picture(*host, "shader_host_third") == second) << "the last good shader keeps drawing";
}

TEST(ShaderHost, a_failure_in_the_appended_code_is_not_blamed_on_the_file) {
    const std::string text = shader_failure("shaders/a.wgsl", 3, "2:5: bad\n40:1: worse\n");
    EXPECT_NE(text.find("shaders/a.wgsl:2:5: bad"), std::string::npos) << text;
    EXPECT_NE(text.find("in the engine's appended shader code: 40:1: worse"), std::string::npos) << text;
}

TEST(ShaderHost, a_broken_shader_that_nothing_uses_fails_no_script) {
    write_shader(broken);
    const auto host = host_of(ScriptSource{.name = "t.cmds", .text = "wait 40\nquit\n"});
    const auto progress = run(*host);
    EXPECT_EQ(progress.kind, engine_core::ScriptProgress::Kind::Passed) << progress.failure << log_of(*host);
}

TEST(ShaderHost, an_error_on_a_last_line_without_a_newline_is_the_files) {
    write_shader("fn material_color(in: VertexOutput) -> vec4<f32> {\n    return nothing_here; }");
    const auto host = host_of(ScriptSource{.name = "t.cmds", .text = "shader.apply cube test\nquit\n"});
    const auto progress = run(*host);
    EXPECT_NE(progress.failure.find("shaders/test.wgsl:2:"), std::string::npos) << progress.failure;
}

}  // namespace
}  // namespace retreat::engine_platform
