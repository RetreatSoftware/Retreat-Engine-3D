// Ports the Rust tests of visuals.rs, hit_flash.rs, material_glow.rs, visual_effects.rs and visuals_commands.rs that
// need no GPU: what the commands put on an entity and which mesh entities and materials come out of it.
#include "retreat_engine_visuals/visuals.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <numbers>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/visual_effects.hpp"
#include "retreat_engine_assets/assets.hpp"
#include "retreat_engine_assets/shapes.hpp"
#include "retreat_engine_core/app_runner.hpp"
#include "retreat_engine_core/engine_install.hpp"

namespace retreat::engine_visuals {
namespace {

using engine_api::Entity;
using engine_api::World;
using engine_assets::MeshRenderer;

constexpr std::int64_t tick_ns = 15'625'000;

class Visuals : public ::testing::Test {
protected:
    Visuals() {
        engine_core::install_engine_commands(app, 0);
        install_visuals(app, true);
        EXPECT_TRUE(runner.start());
    }

    World& world() {
        return app.world();
    }
    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            runner.update(tick_ns);
        }
    }
    void run(const std::string& line) {
        const auto done = engine_api::run_command_line(world(), line);
        EXPECT_TRUE(done) << line << ": " << (done ? "" : done.error().message);
    }
    std::string refusal(const std::string& line) {
        const auto done = engine_api::run_command_line(world(), line);
        return done ? std::string("(accepted)") : done.error().message;
    }
    Entity named(const std::string& name) {
        const auto found = world().find_by_name(name);
        EXPECT_TRUE(found) << name;
        return found ? *found : Entity{};
    }
    const MeshRenderer& renderer(const std::string& name) {
        return world().get<const MeshRenderer>(named(name));
    }
    /// A named entity with one child mesh drawing a glTF material named `shine`.
    void spawn_model(const std::string& name) {
        const Entity root = *world().spawn_named(name);
        const Entity part = *world().spawn_named(name + "/part");
        auto material = std::make_shared<engine_assets::MaterialAsset>();
        material->id = engine_assets::next_asset_id();
        material->name = "shine";
        material->emissive = {2.0F, 0.0F, 0.0F};
        world().add<MeshRenderer>(part, MeshRenderer{.mesh = engine_assets::cube_mesh(1.0F), .material = material});
        world().set_parent(part, root);
    }

    engine_api::App app;
    engine_core::AppRunner runner{app};
};

TEST_F(Visuals, AShapeIsAChildThatFollowsTheComponentAndLeavesWithIt) {
    run("visual.spawn_prop crate 0 1 0");
    run("visual.set_box crate 1 2 3 1 0 0 0");
    frames(1);
    const Entity child = named("crate/box");
    EXPECT_EQ(world().parent_of(child), named("crate"));
    EXPECT_FLOAT_EQ(world().get<const engine_api::Transform>(child).scale.y, 2.0F);
    EXPECT_TRUE(renderer("crate/box").casts_shadow);

    run("visual.set_box crate 1 4 3 1 0 0 2");
    frames(1);
    EXPECT_EQ(named("crate/box"), child);
    EXPECT_FLOAT_EQ(world().get<const engine_api::Transform>(child).scale.y, 4.0F);
    EXPECT_FALSE(renderer("crate/box").casts_shadow) << "what glows casts no shadow";

    world().remove<engine_api::BoxVisual>(named("crate"));
    frames(1);
    EXPECT_FALSE(world().find_by_name("crate/box"));
}

TEST_F(Visuals, DiscsAndRectsAreUnlitSeeThroughAndAsserted) {
    run("visual.spawn_prop zone 0 0 0");
    run("assert.disc zone gone");
    run("visual.set_disc zone 2 0.5 1 0 0 0.5");
    run("visual.set_ground_rect zone 2 6 1 0 0 0.5");
    frames(1);
    const MeshRenderer& disc = renderer("zone/disc");
    EXPECT_TRUE(disc.material->unlit);
    EXPECT_EQ(disc.material->alpha_mode, engine_assets::AlphaMode::Blend);
    EXPECT_FALSE(disc.casts_shadow);
    run("assert.disc zone shown 2");
    run("assert.ground_rect zone shown 2 6");
    EXPECT_NE(refusal("assert.disc zone shown 3").find("`zone`'s disc has radius 2.000, not 3"), std::string::npos);
    EXPECT_NE(refusal("assert.ground_rect zone gone").find("`zone` still draws a ground rectangle"), std::string::npos);
    EXPECT_NE(refusal("assert.disc zone big").find("the disc is shown or gone"), std::string::npos);
}

TEST_F(Visuals, WrongNumbersAreRefusedWithTheRustMessages) {
    run("visual.spawn_prop thing 0 0 0");
    EXPECT_NE(refusal("visual.set_color thing 2 0 0").find("colors are between 0 and 1"), std::string::npos);
    EXPECT_NE(refusal("visual.set_sphere thing 0 1 1 1 0").find("the radius is positive and the glow not negative"),
              std::string::npos);
    EXPECT_NE(refusal("visual.set_box thing 1 0 1 1 1 1 0").find("the size is positive and the glow not negative"),
              std::string::npos);
    EXPECT_NE(refusal("visual.material_glow thing shine -1").find("the factor is 0 or more"), std::string::npos);
    EXPECT_NE(refusal("visual.spawn_prop thing 0 0 0"), "(accepted)") << "the name is taken";
}

TEST_F(Visuals, AColorRecolorsACopyAndAFlashPutsTheLookBack) {
    spawn_model("dummy");
    const auto original = renderer("dummy/part").material;
    run("visual.set_color dummy 0 1 0");
    frames(1);
    const auto green = renderer("dummy/part").material;
    EXPECT_NE(green, original);
    EXPECT_FLOAT_EQ(green->base_color[1], 1.0F);
    EXPECT_FLOAT_EQ(original->base_color[0], 1.0F) << "the shared material is not edited";

    run("visual.hit_flash dummy");
    frames(1);
    run("assert.hit_flash dummy red");
    frames(7);
    run("assert.hit_flash dummy white");
    EXPECT_NE(refusal("assert.hit_flash dummy none").find("`dummy` is drawn white, not none"), std::string::npos);
    frames(7);
    run("assert.hit_flash dummy none");
    EXPECT_FALSE(world().has<engine_api::HitFlash>(named("dummy")));
    EXPECT_FLOAT_EQ(renderer("dummy/part").material->base_color[1], 1.0F);
    EXPECT_FLOAT_EQ(renderer("dummy/part").material->base_color[0], 0.0F);
}

TEST_F(Visuals, AGlowScalesTheNamedMaterialAndGivesItBack) {
    spawn_model("crystal");
    const auto original = renderer("crystal/part").material;
    EXPECT_NE(refusal("assert.material_glow crystal shine 0 1").find("no part of `crystal` draws material `shine`"),
              std::string::npos);
    run("visual.material_glow crystal shine 0.5");
    frames(1);
    EXPECT_FLOAT_EQ(renderer("crystal/part").material->emissive[0], 1.0F);
    run("assert.material_glow crystal shine 0.4 0.6");
    EXPECT_NE(refusal("assert.material_glow crystal shine 1 2").find("glows at 0.500, not within 1 to 2"),
              std::string::npos);
    world().remove<engine_api::MaterialGlow>(named("crystal"));
    frames(1);
    EXPECT_EQ(renderer("crystal/part").material, original);
}

TEST_F(Visuals, HideAndShowOnlyMarkTheEntity) {
    spawn_model("dummy");
    run("visual.hide dummy");
    EXPECT_TRUE(world().has<engine_api::HideVisuals>(named("dummy")));
    run("visual.show dummy");
    EXPECT_FALSE(world().has<engine_api::HideVisuals>(named("dummy")));
}

TEST_F(Visuals, AnEffectPlaysOnceGrowsAndEnds) {
    run("effect.play boom 0 0 0 4 1 0 0 4");
    run("effect.play boom 0 0 0 4 1 0 0 4");
    frames(1);
    run("assert.effects_played 1");
    run("assert.effect_visible boom");
    const float first = world().get<const engine_api::SphereVisual>(named("effect/boom")).radius;
    frames(2);
    EXPECT_GT(world().get<const engine_api::SphereVisual>(named("effect/boom")).radius, first);
    frames(4);
    EXPECT_NE(refusal("assert.effect_visible boom").find("no effect `boom` is showing"), std::string::npos);
    EXPECT_FALSE(world().find_by_name("effect/boom/sphere"));
}

TEST(VisualMotion, TurnsAroundTheEntityAndBobsAboveAndBelow) {
    const engine_api::VisualMotion motion{.turn = std::numbers::pi_v<float>, .bob_height = 0.5F, .bob_seconds = 4.0F};
    const engine_api::Transform base{.translation = {1.0F, 0.0F, 0.0F}};
    const engine_api::Transform moved = motion_applied(motion, base, 1.0);
    EXPECT_NEAR(moved.translation.x, -1.0F, 1e-4F);
    EXPECT_NEAR(moved.translation.y, 0.5F, 1e-4F);
    EXPECT_NEAR(motion_applied(motion, base, 3.0).translation.y, -0.5F, 1e-4F);
}

TEST_F(Visuals, AGlowChangedDuringAHitFlashIsNotLeftAtTheOldFactor) {
    spawn_model("crystal");
    run("visual.material_glow crystal shine 0.5");
    frames(1);
    run("visual.hit_flash crystal");
    frames(1);
    run("visual.material_glow crystal shine 0.25");
    frames(30);
    EXPECT_FLOAT_EQ(renderer("crystal/part").material->emissive[0], 0.5F);
    run("visual.hit_flash crystal");
    frames(1);
    world().remove<engine_api::MaterialGlow>(named("crystal"));
    frames(30);
    EXPECT_FLOAT_EQ(renderer("crystal/part").material->emissive[0], 2.0F);
}

}  // namespace
}  // namespace retreat::engine_visuals
