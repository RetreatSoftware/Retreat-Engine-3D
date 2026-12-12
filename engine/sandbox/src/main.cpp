// The C++ Engine Sandbox (task E3): the smallest app, which proves the platform layer. It adds no game plugins; the
// engine's own commands (`snapshot`, `render.*`, `wait`, `quit`, `assert.entity_exists`) are what its verify scripts
// drive. Later tasks add the sandbox's modules here, as the Rust sandbox's `main` does.
#include "retreat_engine_platform/platform.hpp"

namespace {

void add_sandbox_plugins(retreat::engine_api::App& /*app*/) {}

}  // namespace

int main(int argc, char** argv) {
    return retreat::engine_platform::launch(argc, argv, "Retreat Engine Sandbox", &add_sandbox_plugins);
}
