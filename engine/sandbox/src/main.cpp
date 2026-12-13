// The C++ Engine Sandbox (task E3): the smallest app, which proves the platform layer. The engine's own commands
// (`snapshot`, `render.*`, `input.*`, `wait`, `quit`, ...), the physics commands and the tally demo are what its
// verify scripts drive. Later tasks add the sandbox's modules here, as the Rust sandbox's `main` does.
//
// Input demo (task U3): the action `sandbox_hit` (Space) runs `sandbox.input_hit`, which counts, so a script or a
// real-input check can prove a press reaches its command (`assert.sandbox_input_hits <n>`).
#include <cstdint>
#include <expected>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_physics_cmd/physics_commands.hpp"
#include "retreat_engine_platform/platform.hpp"
#include "tally.hpp"
#include "ui_demo.hpp"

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

void add_sandbox_plugins(api::App& app) {
    retreat::engine_physics_cmd::install_physics_commands(app);
    retreat::sandbox::install_tally(app);
    sandbox::install_ui_demo(app);
    app.insert_resource(InputHits{});
    api::register_command(app, "sandbox.input_hit", "sandbox.input_hit", &input_hit_command);
    api::register_command(app, "assert.sandbox_input_hits", "assert.sandbox_input_hits <n>",
                          &assert_input_hits_command);
    api::register_action(
        app, {.id = "sandbox_hit", .command_line = "sandbox.input_hit", .default_keys = {api::InputKey::Space}});
}

}  // namespace

int main(int argc, char** argv) {
    return retreat::engine_platform::launch(argc, argv, "Retreat Engine Sandbox", &add_sandbox_plugins);
}
