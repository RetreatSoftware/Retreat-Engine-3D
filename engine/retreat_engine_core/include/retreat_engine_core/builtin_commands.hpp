// Commands every Retreat app has that need nothing but the core: `wait`, `quit` and `assert.entity_exists`.
// (`assert.position` needs a Transform and arrives with the physics and render tasks; `state.hash` with physics.)
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_core {

// Set by `quit`; the script runner ends the script after that line and clears it.
struct QuitRequested {
    bool pending = false;
};

void install_builtin_commands(engine_api::App& app);

}  // namespace retreat::engine_core
