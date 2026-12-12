// Internal: the command installers of the input library, and state only it uses.
#pragma once

#include <optional>
#include <set>
#include <utility>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/input_key.hpp"

namespace retreat::engine_input {

// Keys that `input.tap` pressed, released after this frame's dispatch.
struct PendingKeyReleases {  // NOLINT(bugprone-exception-escape): moving a std::set or std::map may allocate
    std::set<engine_api::InputKey> keys;
};

// Mouse buttons whose press started on a UI element: not held until released, so clicking an inventory item never
// also swings the weapon.
struct MouseButtonsCapturedByUi {  // NOLINT(bugprone-exception-escape): moving a std::set or std::map may allocate
    std::set<engine_api::InputKey> buttons;
};

// Where the scripted pointer last moved (the queued events apply a frame later).
struct ScriptPointer {
    std::optional<std::pair<float, float>> position;
};

void install_key_commands(engine_api::App& app);
void install_analog_commands(engine_api::App& app);
void install_pointer_commands(engine_api::App& app);

}  // namespace retreat::engine_input
