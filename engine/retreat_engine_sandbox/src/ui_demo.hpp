// The sandbox's UI demo (task U1): the toolbar, pause menu, HUD widgets and themes the Rust sandbox and its menu
// module declare, so the Rust UI scripts run as `scripts/verify/cpp_ui_*.cmds`, and one debug panel for F1.
#pragma once

#include "retreat_engine_api/app.hpp"

namespace sandbox {

void install_ui_demo(retreat::engine_api::App& app);

// The stand-in for the menu module (SandboxParts::demo_menu).
void install_demo_menu(retreat::engine_api::App& app);

// The item grid windows and the greeting text field (ui_demo_items.cpp).
void install_ui_demo_items(retreat::engine_api::App& app);

}  // namespace sandbox
