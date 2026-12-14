// Devices through SDL3, the same code natively and in the browser: SDL events become the engine's InputEvents and
// the engine's CursorRequest becomes SDL's relative mouse mode (pointer lock in a browser).
#pragma once

#include <SDL3/SDL.h>

#include <vector>

#include "retreat_engine_api/world.hpp"
#include "retreat_engine_input/input_events.hpp"

namespace retreat::engine_platform {

// Appends what `event` means for input (nothing for events input does not use). Keys are physical positions
// (scancodes), so WASD stays WASD on every keyboard layout.
void append_input_events(const SDL_Event& event, std::vector<engine_input::InputEvent>& out);

// Takes every pending SDL event into the World's PendingInputEvents and resizes the renderer with the window. True when
// the window was asked to close.
[[nodiscard]] bool poll_sdl_input(engine_api::World& world);

// Makes the UI lay out in the window's logical size (what pointer positions are measured in), which on a scaled
// display is smaller than the pixels the renderer draws.
void lay_out_to_window(engine_api::World& world, SDL_Window* window);

// Applies the World's CursorRequest to the window: the cursor hidden and locked, or free.
// Native: the window sends typed text only while a text field has the focus.
void apply_text_input(engine_api::World& world, SDL_Window* window);

void apply_cursor_request(engine_api::World& world, SDL_Window* window);

}  // namespace retreat::engine_platform
