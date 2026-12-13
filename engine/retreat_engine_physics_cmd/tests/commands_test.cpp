// The physics commands through the script runner: the flow of `scripts/verify/cpp_casts.cmds` in small, and the
// messages of a failing assert.
#include <gtest/gtest.h>

#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_physics_cmd/physics_commands.hpp"

namespace retreat::engine_physics_cmd {
namespace {

struct Harness {
    engine_api::App app;

    Harness() {
        engine_core::install_engine_commands(app, 0);
        install_physics_commands(app);
        EXPECT_TRUE(app.finish().has_value());
    }
    // Empty on success, else the error text.
    [[nodiscard]] std::string run(const std::string& line) {
        const auto result = engine_api::run_command_line(app.world(), line);
        return result ? std::string() : result.error().message;
    }
    void tick() {
        app.run_fixed_tick();
    }
};

TEST(PhysicsCommandsTest, CastsSeeSpawnedBodiesAndIntangibleOnesAreIgnored) {
    Harness h;
    EXPECT_EQ(h.run("physics.spawn_wall wall 3 1 0 0.2 2 2"), "");
    h.tick();
    EXPECT_EQ(h.run("assert.ray_hit wall 2.9 0 1 0 1 0 0 10"), "");
    EXPECT_EQ(h.run("assert.ball_cast_hit wall 2.7 0.2 0 1 0 1 0 0 10"), "");
    EXPECT_EQ(h.run("physics.set_intangible wall 1"), "");
    EXPECT_EQ(h.run("assert.ray_miss 0 1 0 1 0 0 10"), "");
}

TEST(PhysicsCommandsTest, ACharacterGivenAVelocityMovesEachTick) {
    Harness h;
    EXPECT_EQ(h.run("physics.spawn_character hero 0 1 0 0.5 0.4"), "");
    EXPECT_EQ(h.run("physics.set_velocity hero 2 0 0"), "");
    for (int i = 0; i < 64; ++i) {
        h.tick();
    }
    EXPECT_EQ(h.run("assert.ray_hit hero 1.6 4 1 0 -1 0 0 10"), "");
}

TEST(PhysicsCommandsTest, FailuresSayWhatWasFound) {
    Harness h;
    EXPECT_EQ(h.run("physics.spawn_box crate 0 1 0 1"), "");
    EXPECT_NE(h.run("physics.spawn_box crate 0 3 0 1").find("an entity is already named `crate`; choose another name"),
              std::string::npos);
    EXPECT_NE(h.run("physics.spawn_box flat 0 3 0 0").find("<size> must be greater than 0, got 0"), std::string::npos);
    EXPECT_NE(
        h.run("assert.ray_hit crate 9 -5 1 0 1 0 0 10").find("the cast hit `crate` at 4.5, expected `crate` at 9"),
        std::string::npos);
    EXPECT_NE(h.run("assert.ray_miss -5 1 0 1 0 0 10").find("the ray hit `crate` at 4.5, expected nothing"),
              std::string::npos);
    EXPECT_NE(h.run("physics.set_intangible nobody 1").find("no entity is named `nobody`"), std::string::npos);
}

}  // namespace
}  // namespace retreat::engine_physics_cmd
