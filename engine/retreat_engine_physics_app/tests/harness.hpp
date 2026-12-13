// An app with the engine commands and the physics world, driven by command lines and ticks.
#pragma once

#include <gtest/gtest.h>

#include <string>
#include <utility>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/engine_install.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_physics_app/physics_app.hpp"

namespace retreat::engine_physics_app::test {

using coresdk_math::Vec3;

struct Harness {
    engine_api::App app;

    Harness() {
        engine_core::install_engine_commands(app, 0);
        install_physics_app(app);
        EXPECT_TRUE(app.finish().has_value());
        app.world().resource<engine_core::EngineLog>().echo_to_stderr = false;
    }
    [[nodiscard]] engine_api::World& world() {
        return app.world();
    }
    // Empty on success, else the error text.
    [[nodiscard]] std::string run(const std::string& line) {
        const auto result = engine_api::run_command_line(app.world(), line);
        return result ? std::string() : result.error().message;
    }
    void ok(const std::string& line) {
        EXPECT_EQ(run(line), "") << line;
    }
    void ticks(int count) {
        for (int i = 0; i < count; ++i) {
            app.run_fixed_tick();
        }
    }
    [[nodiscard]] engine_api::Entity named(const std::string& name) {
        const auto found = world().find_by_name(name);
        EXPECT_TRUE(found.has_value()) << name;
        return found.value_or(engine_api::Entity{});
    }
    [[nodiscard]] Vec3 position(const std::string& name) {
        return world().get<engine_api::Transform>(named(name)).translation;
    }
    [[nodiscard]] std::uint64_t hash() {
        return compute_state_hash(world()).value;
    }
    // Every logged line, joined.
    [[nodiscard]] std::string log() {
        std::string all;
        for (const auto& line : world().resource<engine_core::EngineLog>().lines) {
            all += line + "\n";
        }
        return all;
    }
    // A 20 m fixed slab whose top is at y = 0.
    void ground() {
        ok("physics.spawn_wall ground 0 -0.5 0 40 1 40");
    }
};

}  // namespace retreat::engine_physics_app::test
