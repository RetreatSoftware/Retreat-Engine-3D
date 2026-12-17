// Texture hot reload and `texture.wait_for_reload` (Rust: scripts/verify/hot_reload_texture.sh): a file that changes on
// disk is read again, a half-written one keeps the old pixels.
#include "retreat_engine_assets/hot_reload.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_assets/asset_commands.hpp"
#include "retreat_engine_assets/asset_server.hpp"
#include "retreat_engine_assets/assets.hpp"
#include "retreat_engine_assets/shapes.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_assets {
namespace {

// This test process's own folder (sessions and the check queue run these tests at once, so a fixed name in the shared
// temp folder is written by all of them), removed when the process ends.
std::filesystem::path test_folder() {
    static const std::filesystem::path folder = [] {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        static int anchor = 0;
        return std::filesystem::temp_directory_path() / ("retreat_hot_reload_test_" + std::to_string(stamp) + "_" +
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

void copy_texture(const char* from) {
    std::filesystem::create_directories(test_folder() / "textures");
    std::filesystem::copy_file(std::filesystem::path(RETREAT_TEST_ASSETS) / from,
                               test_folder() / "textures" / "probe.png",
                               std::filesystem::copy_options::overwrite_existing);
}

class HotReload : public ::testing::Test {
protected:
    HotReload() {
        copy_texture("textures/checker.png");
        engine_core::install_engine_commands(app, 0);
        install_asset_commands(app, std::make_unique<SyncAssetBackend>(folder_reader(test_folder().string())), true);
        app.world().insert_resource(AssetFolder{.path = test_folder().string()});
        EXPECT_TRUE(runner.start());
        const auto ground = app.world().spawn_named("ground");
        app.world().add<MeshRenderer>(
            *ground, MeshRenderer{.mesh = plane_mesh(1.0F), .material = plain_material(1.0F, 1.0F, 1.0F)});
    }

    std::string run(const std::string& line) {
        const auto done = engine_api::run_command_line(app.world(), line);
        return done ? std::string() : done.error().message;
    }
    bool busy() {
        return app.world().resource<engine_core::PendingCommandWork>().is_busy();
    }
    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            runner.update(1'000'000);
        }
    }

    engine_api::App app;
    engine_core::AppRunner runner{app};
};

TEST_F(HotReload, a_changed_texture_file_is_loaded_again_and_ends_the_wait) {
    ASSERT_EQ(run("material.set_texture ground textures/probe.png"), "");
    frames(40);
    const auto texture = app.world().resource<AssetServer>().held_texture("textures/probe.png");
    ASSERT_NE(texture, nullptr);
    const std::uint32_t before = texture->version;

    ASSERT_EQ(run("texture.wait_for_reload textures/probe.png"), "");
    frames(40);
    EXPECT_TRUE(busy()) << "nothing changed yet";

    // A file written only in part keeps the old pixels.
    std::ofstream(test_folder() / "textures" / "probe.png", std::ios::binary) << "half";
    frames(60);
    EXPECT_EQ(texture->version, before);
    EXPECT_EQ(texture->state, AssetState::Ready);

    // The whole file again with another size; a PNG reader stops at its end chunk.
    copy_texture("textures/checker.png");
    std::ofstream(test_folder() / "textures" / "probe.png", std::ios::binary | std::ios::app) << "more";
    frames(60);
    EXPECT_GT(texture->version, before);
    EXPECT_FALSE(busy());
}

TEST_F(HotReload, waiting_for_a_texture_nobody_loaded_says_what_to_do) {
    const std::string error = run("texture.wait_for_reload textures/probe.png");
    EXPECT_NE(error.find("is not loaded, so it cannot be reloaded"), std::string::npos) << error;
}

}  // namespace
}  // namespace retreat::engine_assets
