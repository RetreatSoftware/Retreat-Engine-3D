// model.spawn and material.* on the sandbox's own Fox. Ported from model.rs and material.rs.
#include "retreat_engine_assets/asset_commands.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/fetch_backend.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_assets {
namespace {

using engine_api::Entity;
using engine_api::World;
using engine_core::PendingCommandWork;

struct Fixture {
    engine_api::App app;
    engine_core::AppRunner runner{app};

    Fixture() {
        engine_core::install_engine_commands(app, 0);
        install_asset_commands(app, std::make_unique<SyncAssetBackend>(folder_reader(RETREAT_TEST_ASSETS)), true);
        EXPECT_TRUE(runner.start());
    }

    World& world() {
        return app.world();
    }
    std::string run(std::string_view line) {
        const auto result = engine_api::run_command_line(world(), line);
        return result ? std::string() : result.error().message;
    }
    void frame() {
        runner.update(15'625'000);
    }
    PendingCommandWork& pending() {
        return world().resource<PendingCommandWork>();
    }
    Entity named(std::string_view name) {
        const auto found = world().find_by_name(name);
        EXPECT_TRUE(found) << name;
        return found.value_or(Entity{});
    }
    /// The material of the first mesh at or under the entity.
    std::shared_ptr<const MaterialAsset> material_of(Entity entity) {
        if (const auto* renderer = world().try_get<MeshRenderer>(entity)) {
            return renderer->material;
        }
        for (const Entity child : world().children_of(entity)) {
            if (auto found = material_of(child)) {
                return found;
            }
        }
        return nullptr;
    }
};

constexpr std::string_view spawn_fox = "model.spawn fox models/Fox.glb 2 0 0 0.02";

TEST(ModelSpawn, a_model_that_arrives_gives_back_its_pending_work_once) {
    Fixture f;
    ASSERT_EQ(f.run(spawn_fox), "");
    EXPECT_TRUE(f.pending().is_busy());
    f.frame();
    EXPECT_FALSE(f.pending().is_busy());
    EXPECT_FALSE(f.pending().take_failure());
    EXPECT_EQ(f.run("assert.position fox 2 0 0"), "");
}

TEST(ModelSpawn, node_names_are_prefixed_with_the_model_name) {
    Fixture f;
    ASSERT_EQ(f.run(spawn_fox), "");
    f.frame();
    // Fox.glb has a node called `fox`: it must not take the model's name.
    EXPECT_EQ(f.run("assert.entity_exists fox"), "");
    EXPECT_EQ(f.run("assert.entity_exists fox/fox"), "");
}

TEST(ModelSpawn, a_model_despawned_while_loading_gives_back_its_pending_work_once) {
    Fixture f;
    ASSERT_EQ(f.run(spawn_fox), "");
    f.pending().start();  // another piece of work, which the despawn must not end
    f.world().despawn(f.named("fox"));
    f.frame();
    f.frame();
    EXPECT_TRUE(f.pending().is_busy());
    f.pending().finish();
    EXPECT_FALSE(f.pending().is_busy());
}

TEST(ModelSpawn, a_missing_file_fails_the_script_and_removes_the_entity) {
    Fixture f;
    ASSERT_EQ(f.run("model.spawn ghost models/nothing.glb 0 0 0 1"), "");
    f.frame();
    const auto failure = f.pending().take_failure();
    ASSERT_TRUE(failure);
    EXPECT_EQ(failure.value_or("").find(
                  "model `ghost` could not load `models/nothing.glb` (relative paths start in the app's "
                  "assets folder): "),
              0U)
        << failure.value_or("");
    EXPECT_FALSE(f.world().find_by_name("ghost"));
}

TEST(ModelSpawn, bad_arguments_are_refused) {
    Fixture f;
    EXPECT_NE(f.run("model.spawn fox models/Fox.glb 0 0 0 0").find("scale must be a positive number, got 0"),
              std::string::npos);
    EXPECT_NE(f.run("model.spawn fox models/Fox.png 0 0 0 1").find("is not a glTF model"), std::string::npos);
    EXPECT_NE(f.run("model.spawn fox ../Fox.glb 0 0 0 1").find("leaves the assets folder"), std::string::npos);
}

TEST(Material, a_change_copies_the_material_and_leaves_sharers_alone) {
    Fixture f;
    ASSERT_EQ(f.run(spawn_fox), "");
    ASSERT_EQ(f.run("model.spawn other models/Fox.glb 0 0 0 0.02"), "");
    f.frame();
    const auto shared = f.material_of(f.named("other"));
    ASSERT_EQ(f.material_of(f.named("fox")), shared);
    ASSERT_EQ(f.run("material.set_color fox 1 0.5 0"), "");
    const auto changed = f.material_of(f.named("fox"));
    EXPECT_NE(changed->id, shared->id);
    EXPECT_FLOAT_EQ(changed->base_color[0], 1.0F);
    EXPECT_NEAR(changed->base_color[1], 0.2140F, 0.001F) << "sRGB 0.5 in linear";
    EXPECT_EQ(f.material_of(f.named("other")), shared);
}

TEST(Material, set_texture_resets_the_color_and_waits_for_the_file) {
    Fixture f;
    ASSERT_EQ(f.run(spawn_fox), "");
    f.frame();
    ASSERT_EQ(f.run("material.set_color fox 0 0 0"), "");
    ASSERT_EQ(f.run("material.set_texture fox textures/checker.png"), "");
    EXPECT_TRUE(f.pending().is_busy());
    f.frame();
    EXPECT_FALSE(f.pending().is_busy());
    const auto material = f.material_of(f.named("fox"));
    EXPECT_FLOAT_EQ(material->base_color[0], 1.0F);
    EXPECT_EQ(material->base_texture.texture->state, AssetState::Ready);
}

TEST(Material, errors_name_what_is_wrong) {
    Fixture f;
    ASSERT_TRUE(f.world().spawn_named("empty"));
    EXPECT_NE(f.run("material.set_color empty 1 1 1")
                  .find("entity `empty` and its children have no StandardMaterial to change"),
              std::string::npos);
    EXPECT_NE(f.run("material.set_color empty 2 1 1").find("<red> must be between 0 and 1 (sRGB), got 2"),
              std::string::npos);
    EXPECT_NE(f.run("material.set_texture empty textures/a.jpg").find("is not a PNG texture"), std::string::npos);
    ASSERT_EQ(f.run(spawn_fox), "");
    f.frame();
    ASSERT_EQ(f.run("material.set_texture fox textures/nothing.png"), "");
    f.frame();
    const auto failure = f.pending().take_failure();
    ASSERT_TRUE(failure);
    EXPECT_EQ(failure.value_or("").find("texture `textures/nothing.png` could not load"), 0U) << failure.value_or("");
}

// Answers every fetch on the next poll, as a browser answers on a later frame.
class FolderFetcher : public Fetcher {
public:
    void start(std::uint64_t id, const std::string& path) override {
        asked_.emplace_back(id, path);
    }
    std::vector<Fetched> poll() override {
        std::vector<Fetched> out;
        for (const auto& [id, path] : std::exchange(asked_, {})) {
            out.push_back({.id = id, .bytes = folder_reader(RETREAT_TEST_ASSETS)(path)});
        }
        return out;
    }

private:
    std::vector<std::pair<std::uint64_t, std::string>> asked_;
};

TEST(Fetching, a_model_and_a_missing_file_arrive_over_later_frames) {
    FetchingAssetBackend backend(std::make_unique<FolderFetcher>(), std::chrono::microseconds(0));
    backend.start({.ticket = 1, .kind = AssetKind::Model, .path = "models/Fox.glb"});
    backend.start({.ticket = 2, .kind = AssetKind::Texture, .path = "textures/nothing.png"});
    const auto first = backend.poll();
    ASSERT_EQ(first.size(), 1U) << "a zero budget: one import a frame";
    EXPECT_EQ(first[0].ticket, 1U);
    EXPECT_TRUE(first[0].loaded) << first[0].loaded.error();
    const auto second = backend.poll();
    ASSERT_EQ(second.size(), 1U);
    EXPECT_FALSE(second[0].loaded);
    EXPECT_TRUE(backend.poll().empty());
}

}  // namespace
}  // namespace retreat::engine_assets
