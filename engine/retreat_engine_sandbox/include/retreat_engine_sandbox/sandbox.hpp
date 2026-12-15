// Everything the C++ Engine Sandbox adds on top of the engine, as a library: the engine's `retreat_sandbox` and another
// repository's sandbox with more in it (Retreat-Modules' has the gameplay modules) install the same scene and demos.
// Such an executable links `retreat_engine_sandbox` and calls `retreat_engine_sandbox_app(<target>)` (CMake).
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_sandbox {

struct SandboxParts {
    // The stand-in for the menu module (`menu.toggle`, Escape, panel `pause_menu`). Off in an app that installs the
    // real module, whose ids it would clash with.
    bool demo_menu = true;
};

void install_sandbox(engine_api::App& app, const SandboxParts& parts = {});

}  // namespace retreat::engine_sandbox
