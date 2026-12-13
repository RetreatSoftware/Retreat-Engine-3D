// The C++ Engine Sandbox (task E3): the smallest app, which proves the platform layer. It adds the tally demo and the
// physics commands; its verify scripts drive those and the engine's own (`snapshot`, `render.*`, `wait`, `quit`,
// `assert.entity_exists`). Later tasks add the sandbox's modules here, as the Rust sandbox's `main` does.
#include "retreat_engine_physics_cmd/physics_commands.hpp"
#include "retreat_engine_platform/platform.hpp"
#include "tally.hpp"

namespace {

void add_sandbox_plugins(retreat::engine_api::App& app) {
    retreat::engine_physics_cmd::install_physics_commands(app);
    retreat::sandbox::install_tally(app);
}

}  // namespace

int main(int argc, char** argv) {
    return retreat::engine_platform::launch(argc, argv, "Retreat Engine Sandbox", &add_sandbox_plugins);
}
