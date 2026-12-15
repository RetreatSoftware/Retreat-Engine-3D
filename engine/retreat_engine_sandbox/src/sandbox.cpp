// The C++ Engine Sandbox (task E3): the smallest app, which proves the platform layer. The engine's own commands
// (`snapshot`, `render.*`, `input.*`, `wait`, `quit`, ...), the physics commands and the tally demo are what its
// verify scripts drive. Later tasks add the sandbox's modules here, as the Rust sandbox's `main` does.
//
// Input demo (task U3): the action `sandbox_hit` (Space) runs `sandbox.input_hit`, which counts, so a script or a
// real-input check can prove a press reaches its command (`assert.sandbox_input_hits <n>`).
#include "retreat_engine_sandbox/sandbox.hpp"

#include <cstdint>
#include <expected>
#include <string>

#include "boxes.hpp"
#include "pickup.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/game_camera.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_api/light.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/shapes.hpp"
#include "retreat_engine_physics_app/physics_app.hpp"
#include "stripes.hpp"
#include "tally.hpp"
#include "ui_demo.hpp"
#include "walker.hpp"
#include "walker_combat.hpp"

namespace retreat::engine_sandbox {
namespace {

namespace api = retreat::engine_api;

struct InputHits {
    std::uint32_t count = 0;
};

api::CommandResult input_hit_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    ++world.resource<InputHits>().count;
    return api::CommandOutcome::proceed();
}

api::CommandResult assert_input_hits_command(api::World& world, const api::CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::uint32_t>(0, "n");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const std::uint32_t actual = world.resource<const InputHits>().count;
    if (actual != *expected) {
        return std::unexpected(args.failure("sandbox.input_hit ran " + std::to_string(actual) + " times, expected " +
                                            std::to_string(*expected)));
    }
    return api::CommandOutcome::proceed();
}

void spawn_scene(api::World& world) {
    namespace assets = retreat::engine_assets;
    const auto ground = world.spawn_named("sandbox_ground");
    const auto cube = world.spawn_named("sandbox_cube");
    if (!ground || !cube) {
        return;
    }
    // The ground is an 8 m slab whose top is at y = 0; the cube stands on it.
    world.add<api::Transform>(*ground);
    world.add<api::PhysicsBody>(*ground, api::PhysicsBody{.kind = api::PhysicsBodyKind::Fixed,
                                                          .shape = api::PhysicsShape::cuboid({4.0F, 0.5F, 4.0F}),
                                                          .shape_offset = {0.0F, -0.5F, 0.0F}});
    world.add<api::PhysicsBody>(*cube, api::PhysicsBody{.kind = api::PhysicsBodyKind::Fixed,
                                                        .shape = api::PhysicsShape::cuboid({0.5F, 0.5F, 0.5F}),
                                                        .shape_offset = {}});
    world.add<assets::MeshRenderer>(*ground,
                                    assets::MeshRenderer{.mesh = assets::plane_mesh(8.0F),
                                                         .material = assets::plain_material(0.30F, 0.50F, 0.30F)});
    world.add<api::Transform>(*cube, api::Transform{.translation = {0.0F, 0.5F, 0.0F}});
    world.add<assets::MeshRenderer>(
        *cube,
        assets::MeshRenderer{.mesh = assets::cube_mesh(1.0F), .material = assets::plain_material(0.49F, 0.56F, 1.0F)});
    // The Rust sandbox's camera and lamp.
    const auto camera = world.spawn_named("sandbox_camera");
    const auto lamp = world.spawn_named("sandbox_light");
    if (!camera || !lamp) {
        return;
    }
    world.add<api::GameCamera>(*camera, api::GameCamera::looking_at({-2.5F, 4.5F, 9.0F}, {}));
    world.add<api::Transform>(*lamp, api::Transform{.translation = {4.0F, 8.0F, 4.0F}});
    world.add<api::PointLight>(*lamp, api::PointLight{.shadows = true});
}

}  // namespace

void install_sandbox(api::App& app, const SandboxParts& parts) {
    app.add_system(api::Schedule::Startup, api::system_desc("sandbox.spawn_scene", &spawn_scene));
    retreat::engine_physics_app::install_physics_app(app);
    retreat::sandbox::install_tally(app);
    retreat::sandbox::install_drop_box(app);
    retreat::sandbox::install_pickup(app);
    retreat::sandbox::register_stripes(app);
    retreat::sandbox::install_walker(app);
    retreat::sandbox::install_walker_combat(app);
    retreat::sandbox::install_walker_rocket(app);
    ::sandbox::install_ui_demo(app);
    if (parts.demo_menu) {
        ::sandbox::install_demo_menu(app);
    }
    // What a client may ask a server to run (Rust: the sandbox's NetAllowedCommands).
    api::allow_client_command(app, "physics.spawn_box");
    api::allow_client_command(app, "physics.push");
    app.insert_resource(InputHits{});
    api::register_command(app, "sandbox.input_hit", "sandbox.input_hit", &input_hit_command);
    api::register_command(app, "assert.sandbox_input_hits", "assert.sandbox_input_hits <n>",
                          &assert_input_hits_command);
    api::register_action(
        app, {.id = "sandbox_hit", .command_line = "sandbox.input_hit", .default_keys = {api::InputKey::Space}});
}

}  // namespace retreat::engine_sandbox
