// What runs when the app is told to `quit`, before it ends: a network client closes its connection so the server
// hears the leave at once.
#pragma once

#include <vector>

#include "retreat_engine_api/app.hpp"

namespace retreat::engine_core {

using QuitHook = void (*)(engine_api::World&);

// Run by `quit`, in the order they were added.
struct QuitHooks {
    std::vector<QuitHook> hooks;
};

inline void add_quit_hook(engine_api::App& app, QuitHook hook) {
    app.world().init_resource<QuitHooks>().hooks.push_back(hook);
}

}  // namespace retreat::engine_core
