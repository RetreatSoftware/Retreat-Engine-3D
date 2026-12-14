# C++ sandbox parity with the Rust build (migration task S, 2026-12-14)

The gate that closes phase 3. Every engine-only Rust check has a passing C++ version; what needs a module waits for MA.

## Inventory

`same` = the Rust `.cmds` file runs unchanged in C++. All C++ scripts in `CPP_VERIFY_SCRIPTS` run natively headless and in the
browser on WebGPU and WebGL2.

| Rust check (`scripts/verify/`) | C++ version | Status |
|---|---|---|
| animation, camera, commands_smoke, disc_glow, ground_rect, hit_flash, material_change, model_spawn, outfit, perf, prefab, records, sandbox_basic, shader_stripes, skinned_layers, storage, visuals | same | passes |
| audio | cpp_audio | passes |
| sound_events | cpp_sound_events | passes |
| character, combat, rocket, stairs, physics_boxes | cpp_<same name> | passes |
| cursor | same (plus cpp_cursor) | passes |
| input_actions | cpp_input_actions (plus cpp_input) | passes |
| module_state | cpp_module_state | passes |
| motion | cpp_motion (`motion.record` / `assert.motion_even` ported; its CSV has no `animation_time` column) | passes |
| pickups | cpp_pickups | passes |
| hud_boxes, hud_stack, item_grids, text_field, ui_theme, ui_hide_all, toolbar | cpp_ui_<same name> | passes |
| module_menu | cpp_ui_menu (the sandbox's demo menu) | passes; the module itself waits for MA |
| hot_reload_texture.sh | cpp_hot_reload.mjs (gate `cpp_verify:hot_reload`, native only, as in Rust) | passes |
| windowed/text_field_pointer | windowed/cpp_text_field_pointer | by hand, in a window |
| module_fox_walk, module_highscore, module_orbit_camera, module_sfx, module_spawner, module_spawner_input | none | wait for MA1-MA4 (the modules) |

C++ only: cpp_snapshot, cpp_render, cpp_casts, cpp_models, cpp_lighting, cpp_visuals, cpp_ui_debug, cpp_ui_resize (gates
`cpp_browser_resize:*`), cpp_fail_probe, cpp_audio_sound (needs a sound device: by hand with `--sound`).

| Rust browser check | C++ version | Status |
|---|---|---|
| browser:audio, storage, item_grids, perf, hud_boxes, ui_theme | `cpp_browser:<script>:webgpu|webgl2` | passes |
| browser:cursor, text_field_page | `cpp_browser_input:*` (pointer lock, typing into the page field) | passes |
| browser:wasm_tests | C++ wasm unit tests under node (`web-dev`, `web-release`) | dropped: covered |

| Rust network scenario | C++ version | Status |
|---|---|---|
| boxes, boxes_browser | `cpp_net_game` boxes | passes |
| walkers, walkers_browser | `cpp_net_game` walkers | passes |
| walkers_served_page | `cpp_net_game` (the browser opens the server's own page and joins without launch options) | passes |
| players, players_browser, preset_players, preset_players_browser | none | wait for MA1-MA4 (`players`, `orbit_camera`, `menu`); their reference pictures too |

The C++ `boxes` scenario is not the same run: it adds a walker, has one native and one browser client (Rust: two
native ones) and its byte budgets are twice Rust's.

C++ only gates: `cpp_net` (transport under loss and outage), `cpp_platform` (website link).

## Commands

Every engine command of the Rust build (`reference/commands.txt`) is registered in the C++ sandbox. Missing are module
commands only: `fox.*`, `orbit.*`, `player.move`, `score.*`, `sfx.*`, `spawner.rain`.

## Differences reviewed

- **Pictures:** 103 pairs (Rust reference, C++ native, WebGPU, WebGL2) looked at side by side: no visible difference (mean
  pixel difference 0.5 to 1.8 of 255: anti-aliasing and text rasterization). `text_field_typed` shows a caret natively.
  Fog and color grading are not ported (no sandbox script uses them; port with the games).
- **State hashes** differ everywhere physics runs: expected (C++ solver and layout, plan section 3).
- **Fixed by this task:** `assert.tally_absent` counted a retired tally; the toolbar and pause menu ran a placeholder
  command; `sandbox.drop_box`, its key B and the pickup demo were missing.

## Script timing

The same scripts run in the Rust debug build and C++ `native-debug`, probing the exact tick a result flips: hit flash
(red, white, none at waits 1, 6, 7, 13, 14), a one-shot sound ending (waits 1 to 16), `wait_until` on a walker's
position (14 to 18 ticks), an animation clip's time, a falling box and `repeat_until`. Every outcome is the same in both
(a one-off probe, not a gate). Positions in the probes: a walker after 64 ticks `[1.125, 0.9001986, 2.5]` Rust,
`[1.125, 0.9, 2.5]` C++; a box after 32 ticks `y` 1.6054993 against 1.6054996. To repeat one, run the same short script
in both builds with `--headless` and vary the wait, e.g. `visual.hit_flash sandbox_cube`, `wait K`,
`assert.hit_flash sandbox_cube red`, `quit` (hit flash needs rendering).

## Chrome renderer crash on a WebGL2 reload (R5's finding)

Reproduced, not fixed. A web-release sandbox with the Dungeon-Crawler mines (838 prefabs, 238 lamps), left for
`about:blank` and loaded again, sooner or later kills Chrome's renderer process with an access violation (0xC0000005):
RX 7600, ANGLE Direct3D 11, headless Chrome; seen on the 2nd, 4th and 13th load, and one run of 6 loads had none.
Losing the WebGL context on `pagehide` does not prevent it (the 13th load), so it is not shipped. A renderer access
violation is a browser bug (page code cannot cause one); a reload recovers. WebGPU was not tried in the loop. Retest
with a newer Chrome when the crawler runs on C++.

## What later tasks must run

- **MA1-MA4 (modules):** the six `module_*` scripts and the network scenarios `players` and `preset_players`, native and
  browser, with their reference pictures.
- **Games (M, G):** fog and color grading with a picture review; `.ogg` if an asset needs it; bots and the load run;
  culling and a second shadow cascade on WebGL2 if a scene shows the cost.
- **Not covered by any automated check:** native pointer lock, real sound output, the windowed text field, Firefox,
  Safari, a second device.
