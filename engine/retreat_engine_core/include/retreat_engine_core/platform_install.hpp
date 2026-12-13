// The platform contract in an app and its commands (Rust platform_link.rs): `platform.status` and
// `assert.platform_replies <kind> <ok at least>`. A network server links the contract to a website; nothing else does.
#pragma once

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_core {

// Install id "engine.platform". Needs install_engine_commands.
void install_engine_platform(engine_api::App& app);

}  // namespace retreat::engine_core
