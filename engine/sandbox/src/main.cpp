// The C++ Engine Sandbox executable: the sandbox library with its stand-in menu.
#include "retreat_engine_platform/platform.hpp"
#include "retreat_engine_sandbox/sandbox.hpp"

namespace {

void add_sandbox_plugins(retreat::engine_api::App& app) {
    retreat::engine_sandbox::install_sandbox(app);
}

}  // namespace

int main(int argc, char** argv) {
    return retreat::engine_platform::launch(argc, argv, "Retreat Engine Sandbox", &add_sandbox_plugins);
}
