# Retreat-Engine-3D

The 3D game engine of the Retreat ecosystem: rendering, game loop, networking, and other fundamental runtime systems. It integrates gameplay modules from `Retreat-Modules` and is the base that `Retreat-Forge` assembles into playable games.

This file contains project facts and rules only. Personal preferences belong in `CLAUDE.local.md`.

The root `../CLAUDE.md` also applies here. This file may narrow its scope (see "Status") but not relax its rules; its verification and infrastructure rules apply only once this repository has code that needs them.

## Status

The engine is C++ only (`engine/`). The Rust build was deleted on 2026-12-20 (cutover, task X1a of `../CPP_MIGRATION_TASKS.md`); its recorded output stays in `migration/reference/` as goldens, and `migration/parity.md` lists every former check and its C++ version. Where a C++ section below says "as the Rust build" or "the Rust bullets above", the contract it means is the bullet of that title in "Decided technical direction" (kept, rewritten for C++). Do not implement anything beyond what is explicitly requested.

## Ecosystem context

Sibling repositories (cloned next to this one under `Retreat/`):

- `Retreat-CoreSDK` — shared math, data structures, utilities, the shared C++ tooling (CMake, toolchain pins, `cpp.mjs`). Has no Retreat dependencies.
- `Retreat-Modules` — independent gameplay modules (inventory, combat, loot, ...).
- `Retreat-Forge` — builder UI: selects modules, resolves dependencies, builds the game, AI customization.
- `Retreat-Website` — web platform: catalog, accounts, rankings, marketplace.

Vision documents live in the `Retreat` repository: [FRAMEWORK.md](https://github.com/RetreatSoftware/Retreat/blob/main/FRAMEWORK.md) (engine/Forge) and [PLATFORM.md](https://github.com/RetreatSoftware/Retreat/blob/main/PLATFORM.md) (platform). Read `FRAMEWORK.md` before making architectural decisions.

## Decided technical direction

Each bullet is a behavior contract that still holds. Implementation facts live in the `## C++ ...` sections; a bullet that one of them fully records is a one-line pointer.

### Foundations

- **Language and targets:** C++ (rules: root `../CLAUDE.md` "C++ rules"; tools: "C++ toolchain"). Performance is a hard requirement. Targets: native (also the authoritative game server) and WebAssembly for the browser; games run in the player's browser with no download. Both build in CI ("C++ verification").
- **Rendering:** own renderer on Dawn (WebGPU) with a WebGL2 backend; WebGL2 limits are the baseline, WebGPU-only features are optional ("C++ renderer core").
- **Module composition is compile-time.** Each gameplay module is an independent library with a manifest (`module.json`: capabilities, dependencies, compatibility, configuration, the `engine_api` version it needs; "C++ engine core", "The engine API version"). Forge resolves and validates; the build only compiles. No dynamic plugin loading and no custom scripting language for now: keep game logic data-driven and behind contract types so a scripting layer stays possible.
- **Authority:** the server owns game state. Games never mint currency or change balances; economic operations go through the platform adapter ("Platform adapter and deferred identity") to trusted backend services.
- **Contract library `retreat_engine_api`**: the only engine target modules link. Everything a module needs (commands, randomness, physics bodies, input, cameras, sound, animation, saving, records, UI, HUD, themes, networking contract, visuals, map and art zones, platform link) has a library-neutral header there; never expose renderer, physics-library or transport internals to modules.
- **Engine and module changes are generic capabilities, never for one game** (the user's rule, 2026-12-09). A change made because one game needs it is built as a feature every game can use: no game's names, numbers or rules in the engine or a module; what one game wants is that game's configuration (a resource it inserts, data files, its own scripts). Before adding a capability, check it names no game and that a second game could use it unchanged.
- **Engine/module split** (FRAMEWORK.md §12): this repository holds **capabilities** (rendering, input mapping, audio playback, animation playback, storage, UI toolkit, physics simulation, networking); gameplay that decides how a game uses them (camera controllers, character controllers, which sound or clip plays, menus, what gets saved) is a module in Retreat-Modules. A capability belongs here when it needs platform-specific code, a determinism or authority guarantee, or the same behavior in every game. Do not add gameplay to the engine because it is convenient.
- **Modules** are installed with an explicit `install_<module>(App&)` ("C++ engine core"); they live in `Retreat-Modules/modules/` and link only `retreat_engine_api`. The engine sandbox is a library so Retreat-Modules builds its own sandbox with modules in it ("C++ UI", "The sandbox is a library").
- **Physics bodies are engine-owned.** Game and module code adds the contract's `PhysicsBody` (unique `Name`, no parent) and never touches physics-library state; bodies are keyed and ordered by name, never by add order ("C++ physics", task P5).
- **Minimum playable game = tested presets** (decided 2026-11-24). A preset is a module set proven by a check that launches it, drives it by script and writes pictures; Forge offers only checked presets. Each preset gets its own network scenario folder (`preset_<name>`); the first, `players` + `orbit_camera` + `menu`, waits for those modules ("C++ lag compensation and tick pacing", last paragraph). A rendering client must not be the one that moves in such a check: it ticks slower than 64 Hz and its snapshots pause the fixed clock.
- **Scope: 3D only** (2026-11-24). No 2D, no orthographic camera.

### Commands and scripts

- **Commands** ("C++ commands"). Ids are one word, `area.verb` (`assert.position`, `physics.spawn_box`). A handler validates its arguments with `CommandArgs::expect_count` / `parse` so every error names the command, the bad value and the usage. Registering an id twice is fatal. Every entry point (scripts, UI, keys, browser bridge, network inputs) goes through `run_command_line` / `dispatch_command_line`; never call feature logic directly from UI or input code, and never run a command inside another command.
- **Command scripts** (`--commands <file>`, `.cmds`): one command per line, `#` comments and blank lines cost no tick; with a script, time runs exactly one fixed tick per update and the runner runs one line per tick (timing in "C++ commands"). The first failing line logs `file:line: message` and exits with code 1. **`wait_until <max_ticks> <command line...>`** is a script construct (a command cannot run another command): it runs the line every tick until it succeeds and fails with the command's own last error after `max_ticks`, so a script waits for a condition instead of a guessed tick count; while it keeps failing it logs `<file>:<line>: still waiting after <n> of <max> ticks: <error>` every 1920 ticks. **`repeat_until <max_runs> <every_ticks> <condition line...> do <action line...>`** checks the condition every tick and runs the action at once and then every `every_ticks` ticks until the condition succeeds (the action never runs once the condition holds); `every_ticks` after the `max_runs`-th run it fails with "still failing after running `<action>` <n> times, <t> ticks apart: <condition's error>". The rule is the pure `repeat_until_step` (tested). Without a script, time is real (interactive play); `--real-time` makes a script run one line per fixed tick of real time (networked processes).
- **Snapshots** (`snapshot <name>`; names letters, digits, `_`, `-`): pending work holds the script until the PNG is written ("C++ platform"; folder `target/snapshots/cpp/`). Any command whose work finishes on a later frame uses `PendingCommandWork` the same way: no tick runs and simulation time stands still while it waits, and the 30 s timeout counts wall-clock time without progress, each frame gap at most 1 s ("C++ commands"). Open every picture a script writes.
- **Headless** (`--headless`): no window; cameras render offscreen at 1280x720 (a frame renders only while a snapshot is pending, "C++ platform"). Game code never checks headless. **`--no-render`** (with `--headless`): no GPU at all, for processes that only simulate (servers, network-check clients, bots); `snapshot` then fails with its usual message and the resource `NothingDrawn` exists: looks are not built, nothing is loaded, and `ui.press` runs a shown entry's command line itself (no button is built). A real server must not render. **`--software-renderer`**: WARP. Pixels differ between adapters, so compare pictures only within one adapter; cross-platform determinism is checked with `state.hash`.
- **Randomness:** everything that changes game state draws from the `SimulationRng` resource, seeded by `--seed` (default 0). Never create another RNG for simulation, except a **derived stream** (`SimulationSeed::stream(stream, key)`, decided 2026-12-07): a roll that must not move when other systems drew more numbers first (a monster's drop) takes the RNG of a fixed stream id and a key naming the one event; same seed, stream and key, same numbers on every machine and run ("C++ commands" for the formula).
- **Entity names are unique and namespaced.** Commands find entities by `Name`; a lookup that finds two fails; commands that create named entities call `ensure_name_is_free`. Nodes inside a model are named `<model>/<node>` ("C++ engine core", "C++ assets and mesh drawing").
- **State hash** (`state.hash`, `assert.state_hash <0x…>`): FNV-1a 64 (`retreat_engine_physics/fnv1a.hpp`) over every body's name and the exact bits of its pose in name order, then replicated values ("C++ physics", "C++ network replication and prediction"). Every body must be named. To re-record after an intended change: put any value in the assert, rerun, copy the actual value from the assert's own failure message (`state hash is 0x…`), and say why in the commit. Do not copy a `state.hash = …` print from the line before: it is one tick earlier, which differs whenever a body still moves.
- **Third-party assets** live under `sandbox/assets/`, each listed with its license in `sandbox/assets/CREDITS.md`. Prefer small CC0 files; CC-BY needs the credit line. Generated test tones come from `scripts/assets/make_test_sounds.mjs` (CC0).

### Platform, browser and builds

- **Platform layer:** only `retreat_engine_platform/src/native.cpp` and `web.cpp` branch on the platform; one entry point `launch(...)`; the browser bridge `window.__retreat` (`command`, `status`, `snapshot`, `snapshotPng`, `snapshotNames`) ("C++ platform"). Do not assume native capabilities (threads, filesystem, sockets) in the browser; single-threaded wasm is the baseline.
- **Browser build and checks:** `node scripts/web/build_web.mjs --cpp web-dev|web-release` builds a game's page (`web/index_cpp.html`, `web/asset_cache.js`, the wasm, assets, verify scripts); `node scripts/web/run_in_browser.mjs <script.cmds> --web-dir <dir>` (Node 24, no npm packages) runs a script in headless Chrome or Edge through the DevTools protocol, saves snapshots and exits 0/1 ("C++ platform"). A hidden browser pane gets no animation frames, so drive the browser through `run_in_browser.mjs`, not a background tab. `run_in_browser.mjs --size <w>x<h>` sets the window and canvas (default 1280x720; fewer pixels cost SwiftShader less); `--measure` prints, at every `perf-counts` line, the seconds since the page opened, bytes downloaded by kind and per asset folder, and the GPU and renderer processes' memory (`load_measure.mjs`).
- **Browsers at once and the renderer (the user's rules, 2026-12-08).** Any number of browsers may run at once. `run_in_browser.mjs` ends its browser's whole process tree and deletes its profile on every way out (pass, fail, timeout, error, signal), and scripts that start the runner end their children's whole trees on failure (killing the runner alone leaves Chrome running on Windows). Network and load checks still need a quiet PC. **Browser checks draw on the real GPU when the PC has one** (`scripts/web/browser_renderer.mjs`): the runner starts with the platform's default (ANGLE over Direct3D 11 on Windows), reads the page's WebGL2 renderer and restarts on SwiftShader only when that is not a hardware GPU; every run prints `run_in_browser: renderer gpu|swiftshader (<renderer>)`. `--renderer auto|gpu|swiftshader` or `RETREAT_BROWSER_RENDERER` forces one (a forced `gpu` without one fails). Compare pictures only within one renderer. Tests `node --test scripts/web/browser_renderer.test.mjs`.
- **Browser profiles are deleted** (`scripts/web/browser_profiles.mjs`, `kill_stragglers.mjs`). Each run uses a fresh `%TEMP%/retreat-browser-<random>` profile (0.1-0.6 GB; 1840 undeleted runs once filled 84 GB). After the tree kill the runner kills every process that names the profile, then deletes it, retrying every 100 ms for up to 15 s; each new run first deletes profiles older than 24 h. Tests `browser_profiles.test.mjs`, `kill_stragglers.test.mjs`.
- **Release browser build:** `build_web.mjs --cpp web-release [--no-scripts]` is what a game hands to players (`--no-scripts` leaves out `scripts/verify`); `web-dev` is the fast development build. Compressed copies and how they are served: "C++ platform", "Compressed web files". `scripts/web/web_sizes.mjs` is the one rule of what a player downloads.
- **Art cache in the page (decided 2026-12-08).** Game servers answer `no-store`; instead the page keeps art in the browser's Cache Storage: `web/asset_cache.js` `installAssetCache(window, version)` wraps `window.fetch` and serves same-origin `GET`s whose path holds `/assets/` from the cache `retreat-assets-<version>`, storing what it downloads (status 200 only); the wasm, JS, page, scripts and `retreat-server.json` always go to the network. A build with other assets has another version (`scripts/web/asset_version.mjs`) and older caches are deleted at start; no Cache Storage (a plain HTTP LAN page) falls back to the network. `window.__retreatAssetCache()` returns `{hits, downloads, stored, unavailable}` and the runner prints it as `asset-cache ...`. Rejected: a service worker (needs a trusted certificate), cache headers. Tests `asset_cache.test.mjs`.
- **Lean scene:** `--lean-scene` (page `?lean_scene=1`) inserts the marker resource `LeanScene`; the engine decides nothing else, a game reads it and leaves out decorative art.
- **`licensed://`** is a read-only asset source on `assets_licensed/` beside `assets/`, for art a game may not commit (gitignored by the game); `build_web.mjs --licensed <dir>` copies it into a build when it exists (such a build must not be published) ("C++ renderer: instancing, prefabs and art streaming").

### Input, cameras, sound, animation, visuals

- **Input mapping** ("C++ input"). A module declares actions with `register_action(InputAction{id, command_line, default_keys})`. **One-shot:** a bound key just pressed runs the action's command line through `dispatch_command_line`; two actions on one key both run, in id order, once per frame each. **Held:** `InputActions::is_held`, recomputed every fixed tick in set `input.actions` from pressed keys; module systems that read it order after that set. A held-only action uses `command_line = held_only` (an empty string, named so it is greppable). Commands `input.key_down|key_up|tap <key>` (scripts write the same key state a keyboard does), `input.bind|unbind <action> <key>`, `input.list`, `assert.input_held|input_not_held <action>`. An action whose command is not registered, or a duplicate action id, fails at start naming both. **UI comes first:** a press over a panel button, text field or grid window runs no action; while a text field has the focus no action runs or is held. `F1` runs `ui.toggle_debug`; `Digit0`..`Digit9` exist for ability bars.
- **Analog input and cursor capture** ("C++ input"). `AnalogInput::look()` is mouse movement in raw counts since the previous fixed tick (counted only while captured, or added by `input.look`); `AnalogInput::axis(id)` is -1..1 over two held actions (`register_axis`), overridable with `input.set_axis|clear_axis`; neither changes during a replay. **Networked input stays command lines** (no second input channel): a client module formats a tick's values (absolute view angles, not deltas) into a command for `NetInputQueue`; client, server and replays run the same string, and float text round-trips exactly. `CursorCapture{wanted, captured}` (rule: the pure `next_cursor_state`): without a window `captured` follows `wanted`; in a browser a lost lock (Escape) or lost focus sets `wanted` false and a click asks again. Commands `input.capture_cursor|release_cursor`, `assert.input_look|input_axis|cursor_wanted|cursor_not_wanted`.
- **Real clicks and keys** (found 2026-11-29: scripts that use `ui.focus_field` / `ui.press` skip picking, and a real click did not work). `input.pointer_move <x> <y>`, `input.pointer_move_to <entity name>` (center of a drawn UI node), `input.pointer_press|pointer_release [left|right|middle]`, `input.type_keys <text...>`, `input.press_key <Enter|Escape|Backspace|Tab>` go through the same event path a device does, so picking, focus, text editing and actions all run as for a player. A UI check that matters to a player drives these commands, not only `ui.press`.
- **Rebinding keys (2026-12-03).** `KeyCapture` (contract): while it waits, no action runs or is held and the next key or mouse button down is the result; Escape cancels and can never be bound. A label writes `{key:<action>}` for an action's keys (filled at draw time; unknown ids fail at start); never write a key name into a label. Which bindings are offered and saved is a module's decision (`keybindings`).
- **Cameras** ("C++ lighting and cameras"). A camera is an entity with a unique `Name` and a library-neutral `GameCamera{position, target, up, projection}`; the first by name is drawn with and listened from. `projection` is `CameraProjection{fov_degrees}` (perspective only; its numbers checked by `CameraProjection::validate`). `GameCamera::validate` (pure, tested) rejects non-finite values, fov outside 1-179 degrees, position equal to target and `up` parallel to the view; commands validate a copy before storing it, and a direct invalid edit fails the running script. Modules move a camera only by editing `GameCamera`. Commands `camera.set_position|look_at <name> <x> <y> <z>`, `camera.set_fov <name> <degrees>`, `camera.view_entity <name> <entity> <azimuth> <elevation> <distance> <target_height>` (one placement around an entity, pure `orbit_position`). No camera controller in the engine (modules), no camera switching or multiple viewports. To add a projection mode: a mode field with validation and tests, its mapping in the renderer, a command (`camera.set_fov` on another mode must fail clearly, not switch modes).
- **Audio** ("C++ audio" lists the differences). A sound is an entity with a unique `Name` and `SoundPlayback{path, volume 0-2, looping, kind: Effect|Music}`. **Whether a sound plays is logical, never read from the device:** the entity exists until a one-shot's file length has passed on the fixed clock from the tick it started, or until stopped; loops play until stopped; starting `Music` replaces the previous music. So asserts give the same result with no speakers, in CI and in the browser. Commands `audio.play <name> <path> <volume> <once|loop>` (holds the script until the file loads), `audio.music <name> <path> <volume>`, `audio.stop <name>`, `audio.stop_all`, `audio.volume <name> <v>`, `audio.status`, `assert.audio_playing|audio_not_playing <name>`, `assert.audio_volume <name> <v>`, `assert.audio_played <path> [count]`. **Silent verify runs:** a script or `--headless` mutes output unless `--sound` (page `?sound=1`); logical state is unchanged. Browser audio starts suspended until a user gesture (`__retreat.audioState()`). Sound changes no simulation state. No mixing buses, fades or pitch.
- **Sound events and positions.** `SoundEvents::play(SoundEvent{id, path, volume, at: std::optional<SoundPosition>, time: EffectTime})`, called from the simulation, plays each id once per machine through replays and corrections (the pure `OnceQueue`) as an entity `sound/<id>`. `SoundPosition{position, reach}` (also on a looping `SoundPlayback`, following its source): volume from the pure `spatial_mix` (full within 4 m, squared falloff to silence at `reach`), left/right panned to fixed speaker levels. Limits: no front/back, height or occlusion; a mispredicted sound cannot be taken back. Commands `audio.event <id> <path> <volume> <x> <y> <z> <reach>`, `assert.audio_events`, `assert.audio_mix`.
- **Animation** ("C++ animation, skinning and outfits"). A model plays what its `AnimationPlayback{clips: [ClipPlayback{clip, weight 0-1, speed 0-4, looping, mask, time}]}` lists: one clip, or several with weights as a blend; an empty list holds the pose. **Time is the engine's:** each clip's time starts when it joins the list, advances by `fixed tick * speed`, survives weight changes (a speed-driven blend never restarts); finished one-shots leave the list and keep their pose; pose = f(tick), render-only, `state.hash` unchanged. A clip's `time` (a module's own clock) shows exactly that time. A clip the file lacks fails the script naming the file's clips. `AnimationSetup{clips_from, masks: [BoneMask{name, joints}]}` lets a body play another file's clips by joint name; A clip's `mask` plays it on a layer that moves only its mask's joints, replacing its weight's share of the pose below (`masked_layer_weight`). Commands `animation.list|stop <model>`, `animation.play <model> <clip> <once|loop> <speed>`, `animation.blend <model> <clipA> <clipB> <weightB>`, `animation.use_clips <model> <path>`, `animation.mask <model> <mask> <joint...>`, `animation.layer <model> <clip> <base|mask> <weight> <once|loop> <speed>`, `animation.set_time <model> <clip> <seconds>`, `assert.animation_playing|animation_time|animation_weight|animation_ready`. No events and no crossfade of its own (a module fades weights).
- **Outfits.** `CharacterOutfit{attachments, hidden_parts}` beside a `CharacterVisual` draws extra models as children `<name>/outfit/<number>`, hidden until bound. `AttachmentMount` kind `Joint` (field `joint`: a glTF node name) parents a rigid model onto that joint with no offset (modelled in the joint's frame); kind `Skinned` makes a model rigged on the same skeleton follow the character's joints by name. `hidden_parts` hides the character's nodes of those names. A missing joint, part or skin joint fails the running script once with the names that exist. Commands `visual.use_clips <name> <path>`, `visual.attach <name> <model> <joint|skinned>`, `visual.hide_part <name> <part>`, `visual.clear_outfit <name>`, `assert.outfit_ready <name> <pieces>`, `assert.part_hidden <name> <part> <true|false>`.
- **Looks and smoothing** (render only, not synced; "C++ visual primitives and shader materials", "C++ lighting and cameras"). `EntityColor` colors an entity and its descendants copy-on-write; `EntityColorFlat` drops the texture so the color replaces instead of tinting. `CharacterVisual{model, scale, offset, yaw, clips}` draws a child `<name>/visual` (a glTF model, the script waits for it, or the body's shape with a nose towards -Z); removing it despawns that child. `RenderSmoothing{half_life, snap_distance}` interpolates between ticks and fades a correction's jump on the drawn pose only, so simulation reads the true pose. **`HideVisuals` never writes the entity's own state:** an entity's own visibility has one owner and every other reason to hide is a marker (`engine_api::is_drawn`). Modules add looks from synced state. A camera that follows an entity reads its `DrawnPose`. Commands `visual.set_color|set_color_flat|set_character|play|hide|show`, `assert.visual_ready`, `render.smooth`, `assert.drawn_position`.
- **Visual primitives** (render only, same names in "C++ visual primitives and shader materials"): `BoxVisual{size, color, glow}` (`<name>/box`), `SphereVisual{radius, color, glow}` (`<name>/sphere`; glowing ones cast no shadow), `VisualMotion{turn, bob_height, bob_seconds}` turns and bobs the visual children (never the entity) on the fixed clock, **Hit flash** `HitFlash` (flat red 0.1 s, then white 0.1 s, then own materials; inserting again restarts), **Ground discs** `DiscVisual{radius, inner_radius, color, opacity}` (`<name>/disc`, unlit, alpha-blended, no shadow), `MaterialGlow` (scales the emissive of named glTF materials, each part on its own copy), **Ground rectangles** `GroundRectVisual{size, color, opacity}` (`<name>/rect`, turned by the owner's yaw), **Crystal shards** `CrystalVisual{size, color, glow}` (`<name>/crystal`). Commands `visual.set_box|set_sphere|set_motion|hit_flash|set_disc|material_glow|set_ground_rect|set_crystal|spawn_prop`, `assert.hit_flash|disc|material_glow|ground_rect`. **Shader materials** (`shader.apply`, `texture.wait_for_reload`): "C++ visual primitives and shader materials".
- **Bodyless motion.** `NetPose` is the synced pose of an entity without a body (pickups, projectiles); a module dresses it on each machine from synced state. The player's own projectile is drawn predicted (`RenderSmoothing`), other players' at the view tick (`RemoteInterpolation`), visible from the view reaching their birth until it passes their removal. `VisualEffects::play(VisualEffect{id, position, radius, color, glow, ticks, time})` shows a growing sphere once per id (ids kept 1024 live ticks); `EffectTime::RemoteView` waits for the view tick. To let every client see an explosion, keep the exploded entity a few ticks before `RemoveNetEntity`. A mispredicted effect cannot be undone. Commands `effect.play`, `assert.effects_played|effect_visible`.
- **Even motion on screen (fixed 2026-11-26).** Rules: a rewind restores simulation time, never frame time (the overstep survives); anything advanced "per tick" for the screen skips replayed and catch-up ticks; a camera follows the drawn pose after it is computed. Measure with `motion.record <name> <label> <frames>` (writes `target/motion/<label>.csv`: drawn position, camera, view tick, overstep, yaw, animation time), `assert.motion_recorded`, `assert.motion_even <label> <max_error_ms>` (straight walks).
- **Steps, slopes and teleport.** `CharacterStepping{max_step_height, max_slope_degrees}` on a character capsule turns the controller's requested velocity into one that follows walkable ground, climbs steps within the step height and takes out motion into anything steeper (a rising body is left alone); `CharacterGround{grounded, normal}` reports it; both are replicated values. `PhysicsTeleport{position}` puts a body there at rest. Character bodies get no engine gravity (the controller adds its own). Commands `physics.set_stepping|teleport|spawn_ramp`, `assert.grounded` ("C++ physics", task P5).
- **Navigation grids:** "C++ navigation" (commands `nav.path`, `assert.nav_no_path`).

### Assets, prefabs, zones

- **Models, materials, textures:** glTF 2.0, PNG and JPEG; `model.spawn <name> <path> <x> <y> <z> <scale>`, `material.set_color <name> <r> <g> <b>` (sRGB 0-1), `material.set_texture <name> <path>` act on the named entity and its descendants, copy on write ("C++ assets and mesh drawing"). Asset paths are relative to the app's assets folder; `..` is rejected.
- **Prefabs and licensed art** ("C++ renderer: instancing, prefabs and art streaming"). A prefab is a building or prop of many glTF parts in a `.prefab.json` file a game's art pipeline writes (`{bounds_min, bounds_max, parts: [{model, translation, rotation [x,y,z,w], scale}]}`, metres, Y up, `model` relative to the prefab file). Commands `prefab.spawn <name> <path> <x> <y> <z> <yaw_degrees>` (pending work until every part is shown; a missing or broken file fails), `prefab.replace <placeholder> <name> <path> <x> <y> <z> <yaw_degrees>` (then hides the placeholder, whose collision stays; **a missing prefab file keeps the placeholder and the script goes on**, so art that is only on some machines never breaks a check; a broken file still fails), `prefab.spawn_in_background` / `prefab.replace_in_background` (same, without holding the script; a broken file still fails the running script: startup art must not hold a network client's first line), `prefab.wait_loaded` (holds, no tick, until no prefab is loading; a script whose pictures should show the art starts with it), `assert.prefab <name> <shown|missing|not_drawn>`. Each shown prefab and each part file that arrives counts as progress for the pending-work timeout, so waiting for many slow downloads fails only when none progresses for 30 s. Each shown prefab logs `prefab \`<name>\` shown (<path>) in <s> s`.
- **Map zones (decided 2026-12-07).** A game tags static pieces with `MapZone{zone}` and sets `ActiveMapZones{only}` (empty, the default: every zone; or a set of zones) from a system in set `map_zone.systems` (after the tick's commands and input, before the controllers). The engine knows no areas. A tagged fixed body of an inactive zone stops colliding and being cast against, and the entity is hidden by the marker `HiddenByMapZone` (never by writing its own visibility). A character teleported into a zone turned on in the same tick lands on its floor. Switches are part of rollback. Moving bodies are never switched ("C++ physics", task P5).
- **Art zones (decided 2026-12-07).** A game registers each zone's art once (`register_art_zone(zone, place, freed)`, plain function hooks); a module sets `WantedArtZones` (`All` by default) and `RequiredArtZones`. The engine places a wanted, required or script-kept (`art_zone.keep|release`) zone, tagging the parentless named entities its place hook spawns with `ArtZone`, and frees a zone that is none of those (its roots despawned, a prefab that hid a box shows the box again, then the freed hook runs). Status `unplaced | loading | ready`. **Travel decision: a client-side loading screen, not a server wait.** The server never waits for a client's art; while a required zone is not ready `ArtLoadingHold` exists: a full-screen loading screen above every UI, no input action runs or is held, and a running script waits with no tick. Preloading a door's destination makes the wait usually zero. Nothing is placed where nothing is drawn. Commands `art_zone.keep|release|status`, `assert.art_zone <zone> <unplaced|loading|ready>`, `assert.art_loading_hold <on|off>`.

### Saving, records, platform

- **Saving** ("C++ saves and records"). Each module owns **one JSON document** saved under its module id (letters, digits, `_`, `-`: a file name and a storage key). Format `{ "format": 1, "module": "<id>", "version": <n>, "data": {...} }`: a newer `format` is refused; `module` must equal the id it was loaded under; `version` is the module's own data version, and the module migrates older data itself and refuses newer; the engine never reads `data`. Every damaged-document error says what is wrong and to run `save.delete <module>`. Backends: files `saves/<module>.json` natively (temp file then rename), `localStorage` `retreat.save.<module>` in the browser (unavailable is an error). **Under a script the store is in memory**; `save.use_platform_backend` opts in to the real one. Commands `save.write <module> <version> <json>` (JSON without spaces), `save.read|delete <module>`, `save.list`, `save.status`, `save.use_platform_backend`, `assert.save_version|save_field|save_absent`. Saving is local convenience: the platform trusts nothing in a save. One document per module, no encryption or cloud sync.
- **Server records** (the persistent store of an authoritative server: accounts, characters, chests). A record is a versioned JSON document at `RecordKey{owner, part}`: the owner is what it is about (`account/alice`, `character/alice-1`; 1 to 4 segments of lowercase letters, digits, `_`, `-`), the part is the owning module id, so a module saves only its own part. `RecordStore::write(RecordBatch)` applies puts, deletes and "every part of this owner" deletes all or nothing (journal `journal.json` first, finished on the next start after a crash). **Where** (`record_location`): `--records-dir <folder>` when given (also under a script), else memory under a script and in a browser, else `records/` in the working directory; **never on a network client**, so a module that finds no store is not the authority. **Several servers, one folder:** every world server opens the same folder; every read, listing and commit runs under an exclusive lock on `<folder>/.lock`, and `expect_unchanged` on a batch ("this record is still what I read", or still absent) refuses the whole batch with a `Conflict` error if another server changed that record since it was read (read again and decide again). Commands `records.write|read|delete|list|status`, `assert.record_field|record_absent`. Limits: no indexes (a module keeps its own index record); every commit is synchronous (fine for logins, not per-tick writes).
- **Platform adapter and deferred identity (decided 2026-12-09; "C++ website link").** A game server reports economic facts to the platform (Retreat-Website's server API) only through `PlatformLink` (always present): one generic `PlatformCall` per endpoint (`DeclareItemTypes`, `GrantItem`, `ConsumeItem`, `ListItems`, `DeclareBoards`, `ReportScore`), knowing no game; `submit` never blocks; replies arrive as `PlatformReplied` and are counted (`platform.status`, `assert.platform_replies <kind> <ok at least>`). Only a **server** started with `RETREAT_PLATFORM_URL` and `RETREAT_PLATFORM_KEY` (the game's server key; never committed) is linked; a URL without a key stops the launch. Otherwise `NoPlatform` answers `no_platform`, so modules submit without checking; a browser never calls the economic API. `run_id()` differs per server start (idempotency keys of per-run events). A send error, 429 or 5xx is resent with the same idempotency key after 0.5/1/2/4/8 s, then fails `platform_unreachable`. **Identity:** a linked server verifies the play token at the first hello and answers `NetIdentityDecision::Pending` until the reply is in (no welcome, not a refusal; the join timeout bounds the wait), then allows with the platform's per-game player id or denies with the refusal code. The token reaches the client at launch: natively `--identity-token <token>`, in the browser the page's `#play_token=<token>` fragment, removed from the address before the app starts. `--server-offer-file <file>` writes the `retreat-server.json` offer (format: "C++ website link").

### UI

- **UI toolkit** ("C++ UI"; layouts equal the recorded goldens). A module declares a panel with `register_panel(UiPanel{id, title, anchor: TopLeft|TopRight|Center, direction: Row|Column, entries: [UiButtonEntry{id, label, command_line}], visible})`; a click (or `ui.press`) runs the entry's command line through `dispatch_command_line`. **Layout is the pure `compute_panel_layout`** (contract constants: margin 12, gap 8, button height 36, row button width at most 150, column width 220, title 28): rows share the width and shrink in a narrow view, columns shrink their button height in a short view, positions come only from visible entries (hiding a button re-flows the rest), an empty panel lays out to nothing. **Panels stack per corner:** `UiPanels::layouts` stacks shown panels at one top corner downward in id order, so modules' panels never overlap and a hidden one leaves no gap; centered panels do not stack and draw above HUD widgets on a solid backdrop. `UiPanels::set_covered` hides a panel under another window while its owner still sees it visible; `UiPanels::insert_entry` adds a button to another module's panel. Commands `ui.show_panel|hide_panel <panel>`, `ui.hide_entry|show_entry <panel> <entry>`, `ui.press <panel> <entry>` (fails with the reason when the button is not shown), `ui.list`, `assert.ui_panel_state <panel> <shown|hidden>` (the model's state, so it works with nothing drawn). Duplicate panel or entry ids and entries whose command is not registered fail at start. Limits: buttons, text fields, grids and HUD widgets only (no sliders or free scrolling).
- **Text fields** (`register_text_fields(panel, [UiTextField{id, placeholder, max_chars, submit_command, clear_on_submit, empty_submit_line}])`): one-line fields shown before a panel's buttons. A click or `ui.focus_field` focuses; Enter or `ui.submit_field` runs `<submit_command> <text>` (an empty field runs `empty_submit_line`, or nothing) and **releases the focus**, so keys move the character again after chat. While a field has the focus no action runs or is held. Pending presses and submits name their button or field, never a drawn element, so a rebuild between press and release loses nothing. Commands `ui.focus_field|unfocus_field|type_text|set_field|submit_field`, `assert.ui_field|ui_focused|ui_not_focused`. Browser fields: "C++ UI" (page inputs for phone keyboards and IME). No password masking.
- **Debug UI** (decided 2026-12-01). A panel whose id ends in `_test` is drawn only while `UiPanels::debug_shown` is on (off every run; `F1` / `ui.toggle_debug`, `assert.ui_debug <shown|hidden>`); hidden debug panels leave no gap; `ui.press` still drives them, so scripts and bots can.
- **HUD readouts** (`register_hud_widget(HudWidget{id, anchor, kind, visible})`, changed through `UiHud`). Kinds: `Text`, `Crosshair`, `Bar{width, height, stack}` (fill 0..1 from the left), `Map{size}` (rectangles and dot markers in 0..1 map coordinates, y down), `Badge{size, stack}` (a diamond with text left of its stack, one per stack). Pure `compute_hud_layout`: widgets stack per anchor in id order, corner panels push them down, the crosshair is centered with centered text below it, hidden widgets leave no gap; neighbors with the same panel color share one box; bars in one stack share one frame (gap 3, inset 3). Commands `ui.set_text|show_widget|hide_widget|set_text_color|set_panel|clear_panel|set_fill|map_rect|map_marker|clear_map`, `assert.ui_text|ui_text_color|ui_panel|ui_bar|ui_map_markers|ui_map_marker` (colors compared in sRGB).
- **Item grids** (`ui_grid.hpp`). A module writes `UiGridView`s into `UiGrids` (`set_view` only when changed, `remove_view`) in set `ui.write_grid_views`; modules that step aside for windows read them in `ui.read_grid_views`, so everything follows in one frame. The engine turns the mouse into hover, wheel scroll, drag (press on an item), rotate (`R` or right button while dragging), drop (release over a window; outside or `Escape` cancels). A drop runs `<drop_command> <item> <x> <y> <0|1>` (the drop command may carry fixed arguments first) on the next frame; the engine decides nothing about items. Shapes `Cells` (items cover `size` cells, swapped when rotated) and `Slots` (named rectangles). **Layout is pure** (`compute_grid_layout`): windows side by side in `order` then id, centered below the top area and above the bottom HUD, one shared cell size (48 down to 20), never narrower than their title or footer. **Shift-click** on an item of a `Cells` window moves it to the first free place of another `Cells` window (pure `first_free_spot`; `ui.quick_move <grid> <item>`). Hover and target change only when the pointer moves. Commands `ui.list_grids|scroll_grid|drag_start|drag_first|drag_rotate|drag_over|drag_drop|drag_cancel|hover_item|unhover|quick_move`, `assert.ui_grid_item|ui_grid_absent|ui_grid_count|ui_grid_shown|ui_grid_hidden|ui_grid_scroll|ui_grid_lines|ui_tooltip|ui_dragging|ui_images_loaded`. No touch drag yet.
- **UI themes (decided 2026-12-09).** Every UI the engine draws takes fonts, colors and frames from `UiTheme`; `UiTheme::default()` is the look from before themes, so a game without a theme is unchanged, and a game inserts its own before start (`UiTheme::problems` fails the start naming the field). A frame (`UiFrameLook`) is a fill or gradient, border, outline, rounded corners, shadow and optional header band. A theme does not decide layout or the colors a module gives its content; it frames them through pure, tested rules (`hud_panel_fill`, `item_tile_colors`, `tooltip_border`). **Frame art** (`UiTheme::art`, every field optional) puts a 9-slice PNG over menu, header, windows, tooltips, buttons (per state), cells, slots, HUD panels, bars, badge and map, never changing layout; an image is never bigger than the smallest node it frames. `snapshot` and `assert.ui_fonts_loaded` wait for the theme's fonts and art and name a file that failed; a script waits for a theme with **`ui.wait_theme_loaded`** (wall clock, no tick), never a tick count. Demo `sandbox.ui_theme demo|art|default`.
- **World-only snapshots:** `ui.hide_all <on|off>` hides every UI root while on, also roots built later; only drawing changes.

### Networking

- **Networking** (model decided with the user: server-authoritative with client-side prediction; "C++ network core", "C++ network replication and prediction"). Server and client run inside the simulation's own `World`; an in-process harness runs the same code with simulated links (latency, jitter, loss). Tick numbers label the n-th simulated tick on every machine; a client starts round trip + margin ahead of the server. **Inputs are command lines** (everything is a command) queued in `NetInputQueue` and run on the client and the server; the server runs only commands in its allow-list (`NetAllowedCommands`, modules add theirs) and counts refusals. Lines queued before the join are dropped, lines queued during a replay are set aside for the next real tick. The contract a module sees: `NetCommandSender` (who ran the running command), `NetClientJoined|Left|Rejoined`, `NetPlayerIds`, `NetInputQueue`, `NetReplaying`, `NetLocalClient`. **Never despawn an entity with a `PhysicsBody` or replicated values in a networked game:** add `RemovePhysicsBody` / `RemoveNetEntity` (or `physics.remove` / `net.remove`); the engine retires it and despawns it after the rollback window, so peers agree whatever tick each removed it. Replayed ticks re-run module systems, so one-shot effects check `NetReplaying`. A full deterministic match runs faster than real time in the harness; the real-process scenarios run on wall-clock time and real sockets, so they are never sped up.
- **Replicated bodies:** a `PhysicsBody` entity carries `Replicated` (default `Replicated::full()`: `SyncedKind` `Pose`, `Velocity`, `Sleeping`); only dynamic bodies with at least one kind are replicated; `Replicated::local_only()` keeps a body on its machine (never sent, corrected or removed by a correction); a kind not listed is not applied, so the client keeps its own prediction for it. A module declares the same kinds on server and clients.
- **Server hardening** ("C++ network core"). The server trusts nothing a client sends. `ServerLimits` is the one source of every number (datagram and input rates as refilling buckets with bursts, so an honest client that stalled and catches up is not refused; message size; lines per input and line length; how far ahead an input's tick may be; token length; connections; join timeout). Each refusal is a violation; too many in one window mute the connection, the third mute disconnects it. Inputs older than the window are dropped but are not a violation (a slow honest client falls behind). `ServerStats` names every counter; `assert.net_refusals_at_most <n>` checks their sum.
- **Client identity and rejoins** (contract `net.hpp`). A hello carries the token from `NetClientIdentity` (or the client config); with `wait_for_token` the client connects and says hello only once the token is set (`net.identify <token>` or a login module), so a player on a login screen is not timed out. The server's `NetIdentityCheck` decides allow (player id), deny or pending, once per connection. **One connection per player id:** an allowed hello for a player id an open connection holds closes the older one. A player id that joins again writes `NetClientRejoined{client_id, previous_client_id}` in the join tick, so a module can hand that player's entity to the new client id. Client ids are connection ids, never reused. `assert.net_player <client> <player id>`.
- **Module state** ("C++ network replication and prediction"): a registered `NetState` component is rolled back, replicated, predicted and hashed; module rules there. Entities need no physics body (match state is a named entity).
- **Predicted spawns.** A command creates a bodyless replicated entity with `spawn_predicted(world, kind, ...)`; its name is `<kind>/<owner>/<input tick>/<n>` (the same on both machines however late the server runs the input). Every state carries `input_tick`, the highest input of that client the server has run; a predicted entity the server lacks is kept until that passes its input tick by 8 ticks (`prediction_reorder_ticks`), then it was refused or lost and is removed. A rewind before the spawn sets the entity aside and the replay takes it again. No physics bodies.
- **Inputs are repeated until acknowledged** (`input_resend.hpp`). Every input with lines gets the next number and is kept until a state acknowledges it (`inputs_received`); each message carries a run of consecutive kept inputs that fits about 1100 bytes, and **the sweep** starts each message where the previous ended and wraps to the oldest after reaching the newest, so a backlog larger than one message still goes out within a few. The server passes inputs on strictly in number order, each once, holding out-of-order ones; a tick without lines still runs empty only when every earlier input is in. A client far behind checks only the newest ready state per frame (older ones are superseded), and a tick-number jump keeps lines queued for the next tick.
- **Send budget and quantization** (decided 2026-12-08; "C++ network budget, interest and server-driven entities"). Each broadcast to a client lists at most `send_budget_bytes` (2400) beyond what must arrive. Must arrive: everything in a full state, an entity new to the client, the client's own `NetViewer` character and its `NetPrivateTo` entities. The rest go by a priority accumulator (each broadcast an entity waits it gains `1 / (1 + distance / 10 m)` to the client's viewer; listing resets it), highest first, at least one per broadcast, so nothing starves. An entity is listed or held back whole; a held-back entity's tag goes in `deferred`, and the client keeps its own values for it (no correction) and draws it interpolated across held ticks. **Removals are explicit** and repeated a few broadcasts. **No periodic full states:** every message carries `roster`, a fold of the hashes of every value the client should hold; a client out of step asks (`full_wanted`) and gets one full state. A body's shape is sent only when new or changed. **Quantization:** position in 1/4096 m, velocity 1/1024, rotation smallest-three in 16 bits; the server and every predicting client snap each replicated dynamic body's pose to those steps after every tick (networked apps only), so a correction restores the server's very pose; velocities are not snapped. `net.stats` prints `net-send ...` and `net-receive ...`.
- **Private state:** `NetPrivateTo{client_id}` on a replicated entity sends its values only to that client (a bag, a chest, a balance); other clients never create it; an owner change is an explicit removal for the old client. Bodies are never private; the owning module keeps the client id current.
- **Interest by area and distance.** On the server, `NetInterestZone{zone}` names the place an entity is in, `NetViewer{client_id}` marks a client's own character (its zone and position are where the client sees from), `NetInterestRadius{radius}` how far (empty: the whole zone). The pure `is_interesting`: an unzoned entity reaches everyone, a zoned one only clients whose viewer is in the same zone and within the radius (hysteresis 10%: one already seen stays until 10% beyond); **a client without a viewer gets no zoned entity** (a login screen receives none of the world). `NetZoneWide` reaches every viewer of its zone regardless of radius. Bodies and module values alike, together with `NetPrivateTo`, in one per-client view; every client has its own delta encoder. The engine knows no areas: a game module sets zones and viewers. A per-zone grid only picks candidates; the rule is unchanged.
- **Server-driven entities.** `NetServerDriven` (a replicated value) marks an entity only the server can simulate (an AI monster). A client leaves it out of the comparison that decides a correction and writes the server's newest values into the present after every received state, so it never causes a rewind; draw it with `RemoteInterpolation`. On a client it sits at the server's last pose, slightly behind; collisions with it there are approximate.
- **Tick pacing:** "C++ lag compensation and tick pacing". The latency budget: on localhost another player sees an action within `local_latency_budget_ms` (220) of the actor, also after a freeze or slow join within about 5 s (no automated test since Q4a: "Rules without a fast test").
- **Lag compensation:** "C++ lag compensation and tick pacing". The client predicts the present but draws other players at the view tick (6 ticks behind the newest state); the fire input carries that tick and casts judge where moving bodies were then; only poses are rewound (health is judged now).
- **Bots:** `--bots <count> [--bot-first <n>]` ("C++ bots and server send cost"); a bot takes the server's values and predicts nothing.
- **Network commands:** `net.send <command line...>`, `net.identify`, `net.status`, `net.stats` (one `net-stats role=... bytes_sent=... bytes_received=... corrections=... late_inputs=... refusals=...` line), `net.bodies`, `net.states`, `net.remove`, `net.tick_time`, `net.drop_link`, `assert.net_joined|net_clients|net_player|net_bytes_below|net_corrections_at_most|net_late_inputs_at_most|net_refusals_at_most|net_input_wait_at_most|net_tick_time_below`. Corrections and late inputs depend on real timing: bounds are generous on a real network and exact only in the harness.

### Checks, CI, queue

- **CI runs the automated tests only** (the user's rule, 2026-12-17; root `../CLAUDE.md`, "When to run which checks"). `.github/workflows/ci.yml`, job `cpp`, runs on `push`, cancelled by a newer push to the same ref: `cpp.mjs check-toolchain`, `test native-debug`, `test web-dev`, with sccache and a vcpkg binary cache ("C++ toolchain", CI). No session waits for CI.
- **One check runner (decided 2026-12-08; tests only since 2026-12-17).** `node scripts/verify/all.mjs` runs the automated tests and nothing else: the gates named in `TEST_GATES` (`scripts/checks/lane_plan.mjs`, the one list for every repository). `--fast` runs the tests a change can reach. Every other gate (format, tidy, libm scan, ASan, release builds, verify scripts, browser, network and timing) is a tool that runs only when named: `--only <names>` or `--fast --verify <name>`. `--list` prints the plan; `--only` / `--skip` pick gates. The gate list is `scripts/verify/all.mjs` (the one place: add a gate there, never a second list); the C++ gates are defined once in `scripts/checks/cpp_gates.mjs`, verify scripts and simulation folders in `scripts/verify/cpp_lists.mjs`. The runner `scripts/checks/run_checks.mjs` is shared: other repositories load it from `RETREAT_CHECKS_DIR` (set by the queue) or the engine checkout beside them (template `scripts/checks/template/all.mjs`, C++ only; a repository with a `Cargo.toml` keeps its Rust `cargo` gates, as the website does); Retreat-Website, still Rust, loads a pinned copy of `scripts/checks` (its `engine_runner.mjs`), so changes there must keep working for it. **How it runs:** lanes run at once (C++ builds one at a time with ninja at half the threads, native verify scripts against the built `native-debug` sandbox, browser checks against the `cpp_web_page` build), longest path first by the previous run's times (`target/checks/durations.json`); logs `target/checks/<gate>.log`, summary `target/checks/summary.txt`; exit 1 names every failed gate and its log. **Timing gates** (network scenarios) run last, one at a time (a gate that `uses` `RUN_ALONE` runs with no other gate), with no PC-wide lock: every other gate runs at BELOW-NORMAL CPU priority (`gate_priority.mjs`) so the OS serves a timing gate first; which timing gates run is chosen by what changed since the merge base (`whenChanged` in `all.mjs`, `timing_selection.mjs`; `--timing all|none` forces). Before building, the runner cleans a C++ build folder over 10 GB (preset folders first, `vcpkg_installed` only if still over). `cpp_tidy` needs `cpp_native` (its compile database). The vcpkg lock is one per PC: a configure can wait a long time for another session's install, so `cpp` gates time out after 4 h and the queue's whole check after 6 h. Every `spawn` in the check scripts passes `windowsHide: true`. Tests `node --test scripts/checks/*.test.mjs`.
- **Line endings are LF** (task Q3): `.gitattributes` `eol=lf` (root `../CLAUDE.md`, "C++ rules"); after its merges the queue checks out again files a clone kept as CRLF (`refreshStaleLineEndings`, `queue_git.mjs`).
- **C++ in the check runner** (`scripts/checks/cpp_gates.mjs`). Tests run by every check: `cpp_native` (native-debug build and ctest), `cpp_web` (web-dev build, ctest under node), and in `--fast` `cpp_changed` (`cpp.mjs test-changed`: nothing when nothing under `engine/` changed; else the changed libraries' tests and everything linking them; a file outside every library runs all). Tools, by name: `cpp_format`, `cpp_tidy`, `cpp_libm` (`libm_scan.mjs`: simulation code in `CPP_SIMULATION_FOLDERS` calling libm fails; add a new simulation library there), `cpp_asan`, `cpp_release_native`, `cpp_release_web`, `cpp_verify:<stem>`, `cpp_browser:*`, `cpp_net`, `cpp_net_game`, `cpp_platform`. Limit: queue clone paths are about 20 characters longer than a worktree's and Windows long paths are off; keep new folder and test names short.
- **Check queue (decided 2026-12-09; `scripts/checks/queue_*.mjs`, `check_queue.mjs`, `bisect_prefix.mjs`, `queue_git.mjs`).** Sessions do not run the whole check themselves. `node scripts/checks/queue_submit.mjs [--wait]` (after committing; uncommitted tracked changes are refused) writes HEAD to the queue (`%LOCALAPPDATA%/retreat-check-queue/`, `RETREAT_CHECK_QUEUE_DIR` overrides) and a ref `refs/retreat-queue/<id>`, and starts the one runner of the PC when none runs (it exits after 15 idle minutes). The runner runs from a copy of `scripts/checks/` in the queue folder and reloads itself when `origin/main` of the engine's work clone has newer check scripts (`queue_reload.mjs`); after a change to `scripts/checks/` lands, pull the main engine checkout (other repositories submit through it). Each cycle takes every pending submission of one repository and, in its own clone `work/<repo>/`, merges them onto `origin/main` in submission order (one that does not merge fails alone: rebase and submit again), runs `node scripts/verify/all.mjs` once, and on a pass pushes `origin/main` (never forced; a refused push leaves the batch pending, up to 3 times). On a failure it bisects the batch by prefixes: the culprit fails with its log, the verified ones before it are pushed, the rest wait. After a `pass` the session runs `git pull --ff-only`. **Queue errors never blame a commit:** a merge failure is a conflict only when files are unmerged, `reset --hard` is retried, stale `.git/*.lock` files are deleted, any other error retries the batch, and after 3 errors in a row the batch fails saying the queue is at fault. **A pass proves the commits were in the tested tree** (`assertSubmissionsContained`). A check over 6 h is ended with its process tree. `queue_status.mjs [<id>]` shows the queue or a result. Limits: one batch per repository at a time; a submission depending on another repository's unpushed commit is not handled. Tests `check_queue.test.mjs`, `check_queue_runner.test.mjs`.

## Layout

- `engine/` — the C++ engine: `CMakeLists.txt`, `CMakePresets.json`, `vcpkg.json`, `coresdk.pin`, `retreat_deps.cmake`, one folder per library named as its target (`retreat_engine_<part>/{include/retreat_engine_<part>,src,tests}`: `api`, `core`, `platform`, `gpu`, `render`, `assets`, `animation`, `visuals`, `physics`, `physics_app`, `nav`, `input`, `audio`, `ui`, `store`, `net`, `netcore`, `site`, `sandbox`, `probe`), `sandbox/` (the `retreat_sandbox` executable's `main`), `spikes/` (throwaway), `build/<preset>/` (gitignored). Libraries and their contracts: the `## C++ ...` sections.
- `sandbox/assets/` — the sandbox's assets (`models/`, `prefabs/`, `textures/`, `shaders/`, `sounds/`, `ui/`, `fonts/`), credited in `sandbox/assets/CREDITS.md`; copied beside the native executable and into web builds.
- `scripts/checks/` — the shared check runner and queue; `scripts/cpp/` — the `cpp.mjs` shim (tooling from the pinned CoreSDK); `scripts/verify/` — `all.mjs` (the gate list), `cpp_lists.mjs`, the `cpp_*.cmds` verify scripts and the network, platform and browser check drivers (`windowed/` holds scripts that need a real window, `browser/` page-input scripts); `scripts/web/` — `build_web.mjs`, `run_in_browser.mjs` and their helpers; `scripts/assets/` — generators of test assets.
- `web/index_cpp.html` — the browser page (canvas, `window.__retreat`, page text fields, audio unlock); `web/asset_cache.js` — the art cache.
- `migration/reference/` (`values/`, `saves/`, `README.md`) — goldens recorded from the deleted Rust build that C++ tests reproduce; `migration/parity.md` — the parity inventory.

## C++ guide

The engine is C++ only (the port from Rust is finished; plan `../CPP_MIGRATION_PLAN.md`, tasks `../CPP_MIGRATION_TASKS.md`). The C++ sections read in this order, each the one source of truth for its topic (decided by task D1, 2026-12-11):

1. **The rules every C++ task follows** (ownership, errors, determinism, naming, check commands): root `../CLAUDE.md`, "C++ rules". They link here for facts.
2. **C++ toolchain**: pins, the one entry point `cpp.mjs`, folder layout, presets, compile flags and why, code rules, CI. Start here.
3. **C++ verification**: how a change is proven (unit tests, scripts, snapshots, browser, determinism, risk gates).
4. **C++ engine core** (app, scheduler, world, names, time: task E1), **C++ physics**, **C++ renderer**, **C++ network transport**: one decision record per spike (P, R, N) with its numbers and the to-do list for the task that lifts it (P1-P5, R1, N1/N6). A spike folder `engine/spikes/<name>/` is throwaway: lift its parts, do not depend on it.
5. The check runner's and queue's C++ lanes are recorded in "One check runner" and "Check queue", because it is one runner.

Where two records seem to disagree, the later task's record wins and the older one is corrected in the same commit (D1 reconciled T, R, P, N and B on 2026-12-11).

## C++ toolchain

Decided by task T, 2026-12-11.

**One entry point:** `node scripts/cpp/cpp.mjs build|test <preset> | test-changed [<base>] | format | format-check | tidy` from the repository root (`test-changed`: native-debug, only the tests a change since `<base>`, default `origin/main`, can reach; nothing when no C++ changed; added by task B). It checks the pins, loads the MSVC environment and runs cmake/ctest/clang-format/clang-tidy. Never call cmake directly (a native preset stops with a message; a web preset would silently use unchecked tools). `node scripts/cpp/check_toolchain.mjs` says what to install.

**The shared tooling lives in Retreat-CoreSDK** (task C1, 2026-12-11; the record is CoreSDK `CLAUDE.md`, "C++ tooling"): `cpp/cmake/` (`retreat_targets.cmake`, toolchains, triplets, overlay ports), `cpp/toolchain.json`, the canonical `.clang-format` and `.clang-tidy` (the engine root keeps copies, `cpp.mjs sync-config`) and `cpp/tools/` (the tool behind `scripts/cpp/cpp.mjs`). `scripts/cpp/cpp.mjs` here is the shim; the engine pins CoreSDK in `engine/coresdk.pin` (read by `retreat_deps.cmake` and the shim; override for development: `RETREAT_CORESDK_DIR`, refused by the queue). Everything below that names a file in `engine/cmake/`, `engine/toolchain.json` or `scripts/cpp/*.mjs` means the CoreSDK file.

**Pins** (CoreSDK `cpp/toolchain.json`; the copies in `ci.yml` and the triplet are caught by `cpp.mjs check-toolchain` and CoreSDK's `toolchain.test.mjs`): LLVM 22.1.8 in `C:/retreat-tools/llvm-22.1.8` (`RETREAT_LLVM_ROOT` overrides), MSVC toolset 14.52 with SDK 10.0.26100.0, CMake 4.1.2, Ninja 1.13.2, emsdk 6.0.6 (`EMSDK`, else `C:/emsdk`), vcpkg commit ec62869cdd9f (`VCPKG_ROOT`, else `C:/vcpkg`), sccache 0.21.0, Node 24. A standalone LLVM, not Visual Studio's: a VS update would change the compiler and clang-format output without anyone choosing it. The toolset is pinned for the same reason (STL headers, and it is part of vcpkg's cache key). Emscripten carries its own newer clang, so format and tidy come only from the pinned LLVM.

**Layout:** `engine/` holds `CMakeLists.txt`, `CMakePresets.json`, `vcpkg.json`, `coresdk.pin`, `retreat_deps.cmake` and one folder per library, named as its target (`retreat_engine_<part>/{include/retreat_engine_<part>,src,tests}`). Other repositories: CoreSDK `cpp/`, Modules `modules/`, Forge `forge/`, Arena and Dungeon-Crawler `game/`. Targets are prefixed `retreat_<repo>_` (one namespace across repositories). Declare them only with `retreat_add_library` / `retreat_add_test` (`engine/cmake/retreat_targets.cmake`): flags are per target, and each library has one test executable. `.clang-format` and `.clang-tidy` are at the repository root (tools search upwards only); every repository carries a copy of CoreSDK's canonical files, and `format-check` fails when it differs.

**Cross-repository dependencies** (for the tasks that add them): CMake `FetchContent` pinned by commit in one `retreat_deps.cmake` per repository (the commits are in `coresdk.pin` and its siblings; `cpp.mjs` checks them out first and sets `FETCHCONTENT_SOURCE_DIR_<NAME>`, because the triplets and the chainload toolchain are read before CMake runs); the first declaration wins, so the top-level one declares everything. **Bump a pin only to a commit that already passed the queue and is on `origin/main`** (two rounds: the dependency, then the consumer). `vcpkg.json` dependencies do not travel through `FetchContent`: each game lists the union, with the same `builtin-baseline` (the pinned commit). A fetched engine builds no tests (`RETREAT_ENGINE_BUILD_TESTS`).

**Presets** (build folders `engine/build/<preset>/`, gitignored; vcpkg installs in `engine/build/vcpkg_installed/{native,web}`): `native-debug`, `native-release`, `native-asan` (ASan + UBSan), `web-dev` (`-O1`, no debug info), `web-release` (`-Os`). Add vcpkg ports to `engine/vcpkg.json` only in the task that uses them.

**Compile rules and why:**
- `/GF-` on clang-cl (no string pooling), in our targets and in the vcpkg ports: the MSVC CRT and STL libraries are built by cl.exe, both compilers emit an equal literal as one COMDAT, lld-link may keep cl's less aligned copy and clang's `movaps` crashes (found with cl.exe-built ports, spike N). The CTest `retreat_engine_probe_literals_not_pooled` fails without the flag.
- clang-cl `/W4 /WX` (its `-Wall` is `-Weverything`), Emscripten `-Wall -Wextra -Werror`.
- `-ffp-contract=off`, never fast-math or `-mrelaxed-simd`: native and wasm must compute the same bits.
- Static CRT, `/MT` in every preset, and dependencies built release-only **by clang-cl** (CoreSDK `cpp/cmake/triplets/`, "C++ dependencies" below): one runtime library (ASan needs the release CRT), a playable debug build, half the dependency build.
- Debug info is `-gline-tables-only` inside the objects: small, and cacheable by sccache (a shared `.pdb` is not). No precompiled headers until measured (sccache cannot cache clang-cl PCH).
- `-ffile-prefix-map` keeps checkout paths out of objects.
- ASan: dependencies are not instrumented, hence `_DISABLE_{VECTOR,STRING,OPTIONAL}_ANNOTATION`; the runtime libraries are named by hand because CMake calls lld-link itself.
- Wasm: `-fwasm-exceptions` in every object, dependencies included; no pthreads.
- CMake module scanning is off (it defeats sccache).

**Dependencies are built by clang-cl** (task T2, 2026-12-13; how and the guard: CoreSDK `CLAUDE.md` "C++ tooling"). Mixing
cl.exe-built vcpkg ports with our clang-cl code crashed twice (pooled literals, spike N; `std::string` `compare` at `/Od`, E3).
Proven: R1's case (a forced string comparison in the render spike, `/Od`) segfaults with the cl.exe ports and runs with the
clang-cl ones; all 21 test binaries pass on `native-debug`, `native-release` and `native-asan`, as do the C++ verify scripts and
network gates. So `native-debug` and `native-asan` are `/Od` again; `/GF-` stays (the CRT/STL are still cl.exe's).

**Debug build and test times** (12-thread PC, clean build folder, `SCCACHE_RECACHE`): `native-debug` with `/O1` built in 104 s and
tested in 41 s; with `/Od` 86 s and 53 s. `engine/build/` after debug, ASan, release and web: 6.5 GB.

**Cost of the switch** (measured 2026-12-13): the cold build that filled the PC's binary cache took about 27 min once; after it,
a checkout with an empty `vcpkg_installed` restores all 31 native packages in 3 s (configure 84 s), so sessions and queue clones pay
seconds, not the cold build. A CoreSDK pin from before T2 keeps its own cl.exe packages in the same cache.

**Wasm unit tests run under node through CTest** (Emscripten's emulator, emsdk's node; spike P's benchmarks used the system Node 24), not a browser: same V8 float and wasm behaviour, much faster. The browser runner is for what node cannot show and arrives with the bridge (task E3).

**Rules the code must follow** (the full rule set, including everything added by the spikes, is root `../CLAUDE.md`, "C++ rules"; this list is the base of its determinism rules. Natively the standard library is MSVC's, on the web libc++):
- Failures are `std::expected`; exceptions only for fatal errors.
- Simulation code never depends on `std::unordered_*` iteration order, equal-key order of `std::sort`, `<random>` distributions, or libm transcendentals (`sin`, `exp`, `pow`, `lerp`, `hypot`): only `+ - * / sqrt` and rounding are exact on both.
- wasm32 is 32-bit: wire and save formats use fixed-width integers.
- Clamp before float-to-int conversion (out of range differs by target).

**The probe library** (`retreat_engine_probe`) is toolchain proof, not engine code. Its contraction test compiles one file with `-mfma`; checked that `-ffp-contract=fast` makes it fail natively. Also checked that `native-asan` reports a heap overflow and a signed overflow, and that a failing test fails CTest on web-dev.

**CI:** job `cpp` in `ci.yml` (`windows-2025-vs2026`: same presets and STL as the PC) runs the toolchain check, format check, tidy, native-debug and web-dev tests, with sccache and a vcpkg binary cache. The vcpkg cache is saved even when the job fails or is cancelled (a cold Dawn build is about 25 min; first seen passing in run 48816620104). CI uses the runner image's MSVC toolset: when the image drops 14.52 the toolchain check fails, and the pin is raised (here, `toolchain.json`, the triplet) together with the PC's. No Linux job yet; add one when the server must run on Linux.

**sccache across checkouts:** a second checkout hits only when each checkout is its own entry of `SCCACHE_BASEDIRS`, as the queue clones are (measured: 15 of 15 compiles hit across all presets). Two worktrees under one base directory never hit each other (0 of 15): their relative paths hold the worktree name.

**One vcpkg at a time:** every install on the PC takes `C:/vcpkg`'s lock and waits for it (`--x-wait-for-lock`), so a first configure can sit silent for as long as another session's dependency build takes (48 min once, during the phase 0 spikes). It is not hung; do not kill it.

**Measured** (12-thread PC): the very first `native-debug` configure took 475 s (vcpkg's first-run downloads and gtest, 58 s of it gtest); in an existing build folder `test` takes 10 to 30 s per preset (`web-release` 37 s); a rebuild served by sccache 8 to 19 s per preset. `engine/build/` after a test run of all five presets with the spikes' Dawn and SDL3: 4.6 GB (size rule: root `../CLAUDE.md`, "Build size rules", C++ build folders).

## C++ verification

The C++ equivalent of "Verification" below. Same principles (everything is a command, deterministic scripts, headless native first, open every PNG, browser only for what native cannot show); the commands differ. Status: **exists** on `main` (checked 2026-12-11) or **to be added** by the task named. **Only the unit-test rows are checks** (the user's rule, 2026-12-17; root `../CLAUDE.md`, "When to run which checks"); every other row is a tool to run by hand or with `all.mjs --only <gate>`. The gates are defined once in `scripts/checks/cpp_gates.mjs`.

| Proof | Command | Status |
|---|---|---|
| Format | `node scripts/cpp/cpp.mjs format-check` (fix: `format`) | exists; gate `cpp_format` |
| Unit tests, native | `node scripts/cpp/cpp.mjs test native-debug` (one preset: `build`, `test`) | exists; gate `cpp_native` |
| Only the tests a change can reach | `node scripts/cpp/cpp.mjs test-changed` | exists; gate `cpp_changed`, in `--fast` |
| Static analysis (owning memory, naming, bugprone) | `node scripts/cpp/cpp.mjs tidy` (`--no-cache`: check every file again) | exists; gate `cpp_tidy`; parallel, unchanged files that passed are skipped |
| Unit tests, wasm (under node) | `node scripts/cpp/cpp.mjs test web-dev` | exists; gate `cpp_web` |
| Memory and undefined behavior | `node scripts/cpp/cpp.mjs test native-asan` | exists; gate `cpp_asan` |
| Release builds (optimizer, `-Os` wasm) | `node scripts/cpp/cpp.mjs test native-release` and `test web-release` | exists; gates `cpp_release_native` and `cpp_release_web` |
| Toolchain pins | `node scripts/cpp/cpp.mjs check-toolchain` | exists; runs inside `cpp.mjs` |
| Command script, native headless | `<build>/<preset>/<app> --headless --commands scripts/verify/<stem>.cmds`, gate `cpp_verify:<stem>` (pool `native`), list `CPP_VERIFY_SCRIPTS` in `scripts/verify/cpp_lists.mjs` | script runner, `--seed` exist (E2); the app `engine/build/native-debug/sandbox/retreat_sandbox`, headless and snapshots exist (E3); `CPP_VERIFY_SCRIPTS` holds the C++ verify scripts. A C++ script is named `cpp_*.cmds` (the Rust `each` gate leaves those out); a failing one is proven by `cpp_verify_fails:cpp_fail_probe` |
| Snapshot PNG | the `snapshot <name>` command writes `target/snapshots/cpp/<name>.png` (relative to the working directory, like Rust's `target/snapshots/`); open every PNG a script writes | exists (E3: lit test cube, `render.clear_color`, `render.test_cube`); the real renderer is R1 |
| Browser | `node scripts/web/run_in_browser.mjs <script.cmds>` on a `web-*` build, driven through `window.__retreat.command()` / `snapshot()`; any number at once, on the GPU ("Browsers at once and the renderer") | runner exists (the Rust build uses it); the C++ page (`web/index_cpp.html`), bridge and `build_web.mjs --cpp web-dev` exist (E3); gates `cpp_web_page`, `cpp_browser:<stem>:webgpu|webgl2` and `cpp_browser_fails:cpp_fail_probe` ; pictures in `target/snapshots/web_cpp*` |
| Determinism, native vs wasm | `state.hash` equal for one script on every preset that can run it (spike P proves the method with golden constants in unit tests) | unit-test goldens exist; the `assert.state_hash` script check is **to be added by E2/E3** |
| Network | in-process loopback harness plus the real-transport scenarios and the loss, burst and outage gate (see "C++ network transport") | **to be added by N1/N6** |
| Performance | `perf.frame_time` and the other `perf.*` / `assert.*` commands of "Verification", and the physics benchmark `retreat_engine_physics_spike_bench` | commands **to be added by E2/E3**; the benchmark exists in the spike |

**Tidy is checked per file and cached** (task Q2, 2026-12-13; the rule and why it cannot miss an error: CoreSDK `CLAUDE.md`
"C++ tooling", "Fast tidy"): a file is re-checked when anything clang-tidy reads for it changed (itself, an include, its command, a
`.clang-tidy`, the tool), on all 12 threads; passes are shared by every checkout on the PC (`C:/retreat-tools/tidy-cache`). So a
planted error in a header fails every file that includes it, and a session's own run warms the queue's. Measured (engine, 214
files, other sessions building): nothing changed 14 s, one source 57 s, a library header 95 s, `world.hpp` (66 includers) 93 s, no
cache 436 s (was 19-30 min). `clang-analyzer-*` on the gtest files is nearly all of the full time.

**Crash dumps** (2026-12-16; `retreat_engine_platform/crash_dump.hpp`, installed by `launch`, Windows): an unhandled crash
of a native app prints `crash: exception 0x...; minidump <path>` and keeps its exit code. Folder: `RETREAT_CRASH_DIR`, else
`target/checks/crashes`; the check queue sets it to `%LOCALAPPDATA%/retreat-check-queue/crashes` (outlives its clones);
the newest 10 are kept. Not caught: `std::abort`, `__fastfail`. Test: none since task Q4a (it crashed a child process; see "Rules without a fast test"; `git log -- engine/retreat_engine_platform/tests/crash_dump_test.cpp` has it). **Open:** two
Modules preview scripts once ended with 0xC0000005 at or after `quit` on a stalled PC (4 min instead of 3 s); not
reproduced and unexplained. The next one leaves a dump.

Rules for a C++ verify script:
- Same format as the Rust ones (`.cmds`, one command per line, `wait_until`, `repeat_until`), same command ids: a ported script runs unchanged. A command a check needs and does not have yet is part of the task: add it with a test.
- A script is a flow a player could reach; it asserts (`assert.*`) and, for pictures, ends with a `snapshot`. Pictures are compared by eye within one renderer (hardware GPU, SwiftShader or WARP), never against Rust's PNGs; physics `state.hash` values and snapshots are re-recorded once for the C++ build with a side-by-side review (plan section 3), then stay stable.
- Reference output of the deleted Rust build is in `<repo>/migration/reference/` (task G); a port that has a golden file there reproduces it exactly, and a unit test names the file.
- Native verify scripts run `--headless` with the hardware GPU when the PC has one, `--software-renderer` (WARP; the Rust flag name, kept for ported scripts and CI, the spike's `--software` is spike-only) otherwise; the browser runner prints which renderer it used.
- Web unit tests cannot show canvas, input or WebGL2 limits: that is what the browser lane is for.
- **A compile cache must not carry paths between checkouts** (task U3, 2026-12-13). sccache's direct mode replayed the dependency file of whoever compiled first, so the queue clone's build watched headers in the old clone under `%LOCALAPPDATA%` and every `cpp_web` failed with ninja's "Filename longer than 260 characters". `cpp.mjs` sets `SCCACHE_DIRECT=false` and fails a build that depends on another checkout's `build/vcpkg_installed` (CoreSDK `CLAUDE.md` "C++ tooling"); then delete the preset's build folder. Never compile C++ for these trees outside `cpp.mjs`.

## C++ physics

Spike P (2026-12-11), `engine/spikes/physics/` (throwaway; lift the parts, do not depend on it). It proves the plan's own-physics choice: the `physics_boxes` scene settles as the script describes, a box rain of 200 comes to rest (the unit test now rains 24 boxes, no second layer), ten boxes stack and sleep, fast boxes stop at a thin wall, a character walks up a step and a gentle slope and stops at a ledge and a steep one, and state and full hashes are bit-equal on `native-debug`, `native-release`, `web-dev` and `native-asan` (golden constants in `tests/world_test.cpp` and `math_test.cpp`; a target that differs fails its own test run). An Opus advisor reviewed the design and the code.

**Approach (P1-P5 keep unless measured otherwise).**
- `float` everywhere, own `Vec3`/`Quat`/`Mat3`, own `sin`/`cos`/`atan2` polynomials, own `min_of`/`max_of`/`clamp` (the `std` ones differ for NaN and signed zero). Only `+ - * / sqrt` in the step. The trig belongs in CoreSDK (gameplay yaw needs it too), not in physics.
- Fixed tick 1/64 s, gravity -9.81, friction 0.5 (0 for a character), restitution 0, density 1: as the Rust build.
- Broad phase: stateless sort-and-sweep, then pairs sorted by body id. Solve order never follows the broad phase.
- Box-box: SAT over 15 axes with penalties for edges and for B's faces and **hysteresis on the previous tick's axis** (stored with the contact), then face clipping to 4 points or one edge-edge point. Capsules and balls are a core segment plus radius. Warm starting matches **feature ids**, not positions.
- Speculative contacts with margin 0.02 + relative speed per tick, capped at 4 m (about 256 m/s); no sweep-based CCD yet. Fast spinning thin bodies can still tunnel.
- Solver: TGS Soft as Box2D v3 (4 substeps, one biased and one relax iteration, contact 30 Hz, damping 10, push at most 3 m/s), no gyroscopic term.
- Sleeping by union-find islands (lowest id is the root) after 0.5 s below 0.05 m/s and 0.1 rad/s. `teleport` and `remove` wake what touched the body.
- State: one value type; static bodies are shared (copy on write), so a snapshot is a plain copy of the moving bodies, contact cache and free list. A rerun from a copy gives the same full hash.
- Casts: conservative advancement (the distance along a straight path is convex, so Newton steps never pass the hit); the character stepping is a line-for-line port of `character_stepping.rs`. A cast starting in overlap returns distance 0.
- The step aborts on a non-finite body (a NaN hashes differently on each target).

**Step cost** (box rain, one thread, 12-thread PC; `retreat_engine_physics_spike_bench`, `native-release` and `web-release` under node 24). Averages while the pile forms, median at rest:

| Bodies | Falling, native / wasm | At rest, native / wasm | Snapshot copy, native / wasm |
|---|---|---|---|
| 200 | 0.22 / 0.28 ms | 0.03 / 0.02 ms | 30 / 22 µs |
| 1000 (about 2400 contacts) | 3.9 / 4.6 ms | 0.24 / 0.25 ms | 120 / 117 µs |

The snapshot numbers are 100 fresh copies kept alive; wasm is about as fast as native. The tick budget is 15.6 ms.

**What P1-P5 must change or add** (known gaps of the spike):
1. **Order by a stable key, not by body id.** Ids follow add order and a free list; a client that creates bodies in another order than the server would solve in another order and be corrected for ever. Use the name or a replicated network id (the Rust engine creates proxies in name order).
2. A **persistent grid for static bodies** (broad phase and casts scan all statics today; the mines have about 1500) and switching statics off by map zone, waking sleepers that touch them; adding a static under sleepers does not wake them either.
3. **Seams on tiled floors:** speculative contacts will catch on the side face of the next box. Merge touching coplanar static boxes or filter such normals, and test sliding across a seam. Not tried in the spike.
4. Casts at past poses (lag compensation), a rotation argument for shape casts, collision groups and `Intangible`, retired bodies that a restore re-enables, `PhysicsVelocityChange`, snapping poses to wire steps, rolling friction or angular damping (balls roll for ever on flat ground).
5. Snapshots for history: plain-data arrays and interned names (today each copy holds the strings and every contact).
6. **Check MXCSR** (FTZ/DAZ off) at the start of a step natively: a library can set it on the thread and change the bits; wasm never flushes denormals.
7. (Items 1 and 6 are root rules: `../CLAUDE.md` "C++ rules", Determinism.) Golden hashes include the solver's constants and orders: re-record them only for an intended change. They are not comparable with the Rust `assert.state_hash` values.
8. Positional aggregate initialisation is a tidy error (`modernize-use-designated-initializers`; root rules): give math types constructors, write other structs with field names.

**Physics library, task P1 (2026-12-11): `engine/retreat_engine_physics/`** (namespace `retreat::engine_physics`, target `retreat_engine_physics`,
links CoreSDK's `retreat_coresdk_math`; the math rules and the trig names `sine`/`cosine`/`arctangent2` are in CoreSDK `CLAUDE.md` "C++ math").
Lifted from the spike: shapes and bounds, body storage, broad phase. An Opus advisor reviewed the key design; its changes are in. The narrow phase (P2)
and solver (P3) attach behind `BodyStore` and `find_pairs`.
- **Stable solve key (spike finding 1, done).** Every body has a unique `BodyKey` (its entity name, compared as unsigned bytes; a replicated network id
  can be added behind the type). `BodyStore::rank_of(id)` is the body's index among the live bodies of its kind sorted by key: a pure function of the
  live key set, so stores built in any order, or one lacking bodies the other has, rank shared bodies alike. `BodyId` is only a slot handle and has
  **no ordering operators on purpose**. Ranks change on add and remove (renumbered from the changed position, O(n)); never keep one as identity.
  Duplicate keys (across moving and static) and empty keys are errors (`PhysicsError`, `std::expected`), because a retired body keeps its name until it is
  removed. Non-finite values are refused at `add` and in the setters (`set_center`, `set_linear_velocity`), so no NaN reaches the sort.
- **Pair order** (`find_pairs`): sorted by (rank of first, 0 moving / 1 static second, rank of second); in a moving pair `first` has the smaller rank.
  P2/P3 must orient `collide(a, b)`, the SAT axis hysteresis, the contact cache's walk, island roots and `state.hash` by rank/key, never by slot index.
- **Broad phase:** every live moving body (sleepers too, so an awake body finds and wakes them) is swept on x by (low x, rank); a pair needs at least one
  awake moving body. Statics are never swept: `StaticSet` (private) keeps a persistent grid (8 m columns on x and z, `std::map` used for lookup only,
  results sorted by rank, a static wider than 256 columns on an axis is in a "large" list, a query box wider than that scans every static). Cell numbers
  come from the clamped `to_i32_floor`. Statics are add-only for now; a copy of `BodyStore` shares them and the first add after a copy duplicates the list
  (copy on write), so a snapshot is cheap.
- **Tests (`retreat_engine_physics_test`, all five presets):** pair list equals a brute-force oracle on random scenes, identical for eight shuffled add
  orders and the reverse, unchanged by removing and re-adding bodies, sleepers, statics across negative cells, huge and far bodies, speed margin, copy on
  write, errors. **Benchmark** `retreat_engine_physics_bench` (by hand, release): 1000 movers (a quarter asleep) + 1500 statics on 150 m x 150 m:
  `find_pairs` 0.32 ms median native-release, against 0.59 ms for the spike's sweep over every body (which has no key order); the statics grid saves the
  sort of 1500 extra entries, which is why the gain is modest here and larger as statics grow. The spike's own numbers (step 3.9 ms for 1000 falling
  bodies) include the narrow phase and solver, which arrive with P2/P3.
- **Not done, for the tasks named:** interned key table and plain-data snapshots (P5), disabling statics by map zone (P5), `Intangible`/collision groups
  in the pair filter (P3/P4), the contact cache and islands (P3). `finite.hpp` (`is_finite`) belongs in CoreSDK `scalar.hpp` once a second library needs it.

**Narrow phase, contact cache and seams, task P2 (2026-12-11; an Opus advisor reviewed the design).** `collide(Placed first, Placed second,
CollideInput{margin, previous_axis, second_internal}, Manifold)` covers every pair of cuboid, ball and capsule, normal from first to second, at most 4
points, each with a separation and a feature id. Lifted from the spike; changed:
- **Box-box:** 15-axis SAT with hysteresis on the previous tick's axis, stored with its sign (a flipped axis is another axis, in the feature ids too).
  An edge contact needs the closest points inside both edges, else the best face. The reference face is clipped 2 mm wide, so the corners of aligned
  boxes keep their ids (and warm start) while they jitter.
- **Capsules:** parallel ones give two points; a capsule past a face edge uses the true closest direction.
- **`ContactCache::update(store, pairs, settings)`:** contacts in the pair order (rank, never slot), merged against the last tick's, warm started by
  feature id; margin = `contact_margin` + min(relative speed x tick, `max_speed_margin`). A contact with no awake mover is kept, one with a removed body
  dropped. `BodyId` carries a generation, so a reused slot never matches an old contact. `forget_body` purges one and names the movers that touched it.
  Writing a centre or a velocity wakes the body.
- **Seams: internal-face filtering, not merging** (spike finding 3). Merging changes static bodies' identities (casts, `state.hash`, map zones, names)
  and only joins boxes of one size. A static cuboid's face is internal when parallel cuboids of the **same map zone** (`BodyDesc::zone`) cover all of it
  within 5 mm; a box-box axis leaning into an internal face is not chosen, and round shapes drop that part of their normal. Masks are computed when a
  static is added, independent of the add order. `tests/seam_test.cpp` slides every shape over 25 tiles, and shows each one catching without the filter.
  Limits: a partly covered face stays external; turned or non-cuboid neighbours do not cover.
- **For P3:** the solver writes the impulses through `contacts_for_solver()`; island roots by lowest rank, `state.hash` by key. **For P4:** casts need
  the same normal projection for internal faces. **For N1:** a server state applied to a body wakes it.
- **Measured** (`retreat_engine_physics_compare`, run by hand: the spike's box rain, mean of 256 ticks, 12-thread PC): the same contact counts as
  the spike (195 at 200 boxes, 1280 at 1000, about 3400 points). Narrow phase and cache 0.05 / 0.78 ms (`native-release`), 0.08 / 1.25 ms
  (`web-release`); `find_pairs` 0.03 / 0.64 and 0.06 / 0.87 ms.

**Solver, sleeping, filters and the world step, task P3 (2026-12-12; an Opus advisor reviewed the design).** `World` (`world.hpp`) is the
whole physics state as one value: **a copy is a snapshot**, assigning it back restores it, and nothing lives outside it.
- **Body state is the origin and rotation** (not the shape's center, which `MovingBody::center()` derives), so a pose written by a teleport or wire
  snapping is read back with the same bits. `BodyStore::write_motion` writes without waking (solver, later snapping); every other wake goes through
  `BodyStore::wake`, which also resets the still time.
- **Solver** (`src/solver.cpp`, constants in `solver.hpp`): the spike's TGS Soft (4 substeps, one biased and one relax iteration, contact 30 Hz,
  damping 10, push at most 3 m/s, speculative bias, coupled two-tangent friction, warm start by feature id), constraints in contact-cache order
  (rank). Friction is the average of the two bodies (default 0.5), 0 when either is a Character; restitution the average (default 0) by a pass after
  the substeps for points that approached faster than 1 m/s and got an impulse; that extra impulse is not warm started. The Rust build sets neither
  material, so its behavior is the defaults. Speeds are capped at 256 m/s (the broad phase's margin) and 100 rad/s before the first solve and inside each substep; friction below 0 or restitution outside 0 to 1 is refused. No damping,
  no gyroscopic term, no rolling friction.
- **Characters:** no gravity, never rotate (`set_angular_velocity` is `RotationLocked`), never sleep and so keep their island awake.
- **Sleeping** (`src/islands.cpp`): union-find islands (root: lowest rank), 0.5 s below 0.05 m/s and 0.1 rad/s; a whole island sleeps and wakes.
  Waking: a velocity or position write, teleport and remove (wake what touched), an awake body reaching the island, a fixed body added or made
  tangible on top of a sleeper.
- **Filters:** the contract has only `Intangible`, so no layers or sensors exist: an intangible body (moving or fixed) meets only fixed bodies that
  are not intangible. One predicate, `BodyStore::meets` (broad phase; P4's casts use it). Intangible statics are a small list beside the shared
  static set (a door toggling never copies 1500 boxes), and an intangible box stops covering its neighbours' faces (`BodyStore::internal_faces`,
  which recomputes a mask per contact while a neighbour is intangible: cache it before P5 reuses the path).
- **Errors:** `step()` returns `StepError`: a wrong MXCSR steps nothing; an island that got a non-finite value keeps its poses at rest and is named,
  the rest of the world steps. `add` and `set_position` refuse a non-finite center.
- **Hashes:** `hash_state` / `state_hash` feed name, origin and rotation of every body in name order (the Rust layout; P5 filters retired bodies and
  appends module states there; Rust sorted `<name>/physics`, so goldens differ anyway). `full_hash` covers everything that affects the future and no
  slot or id. Goldens in `tests/world_state_test.cpp` are equal on `native-debug`, `native-release`, `native-asan`, `web-dev`, `web-release`.
- **Measured** (`retreat_engine_physics_bench`, spike's box rain, 12-thread PC, native / wasm under node 24; spike in
  brackets): falling mean 200 bodies 0.17 / 0.23 ms (0.22 / 0.28), 1000 bodies 3.3 / 4.3 ms (3.9 / 4.6); at rest median
  0.02 / 0.04 ms (0.03 / 0.02) and 0.15 / 0.31 ms (0.24 / 0.25); snapshot copy at 1000 bodies 107 / 106 us (120 / 117).
- **For P4:** casts skip by the same `meets` flags and project normals off internal faces. **For P5:** disabled (map zone) statics and retired
  bodies go into `meets` and the internal-face rule; interned keys and hot state split for cheap history (a copy still allocates one string per
  moving body). **For N3:** applying server state keeps this side's cached impulses on that body; add a way to drop them
  (`ContactCache::forget_body`) if corrections show it.

**Casts, character CCD and the physics commands, task P4 (2026-12-13; an Opus advisor reviewed the design).**
- **Queries** (`query.hpp`): `cast_ray`, `cast_shape` (box, ball, capsule), `cast_arc` + `arc_directions` are free functions over
  `const BodyStore&` (`world.bodies()`), so they never change the world and will run over a past store. Closest hit; a tie goes to the smaller
  `BodyKey`; a hit names the key and an optional id (a past pose may have no live body). `QueryFilter{exclude, fixed_only}`; intangible bodies
  are never hit (the Rust meaning: casts ignore them, and they meet only fixed bodies). A start overlap is distance 0, and a shape cast that only touches
  at its start hits (at 0) only when it closes on the body, as parry does (`touches_without_closing` in `cast_shapes.cpp`, task A1; before,
  a second cast from where a first stopped hit at 0 and the Arena camera backed into a wall ended 0.18 m from the head); a ray starting inside has
  a zero normal. Arc hits: each body once at its nearest touch, sorted by key. Rules of the narrow phase's seams apply: no normal out of a
  covered face. An invalid cast (non-finite, zero direction, negative distance) hits nothing.
- **Differences from Rust:** a body added this tick is castable at once; `arc_directions` uses CoreSDK trig (bits differ, no shared golden).
  Ray casts and ball casts are analytic, box-box sweeps are a swept SAT, other pairs conservative advancement.
- **Character CCD** (`src/ccd.hpp`): after the substeps, an awake Character that travelled further in the tick than its speculative margin
  covered is swept against fixed bodies only and loses the motion that would carry it into one (it still slides on
  floors and along walls); velocity unchanged, no state. Limits: moving bodies are not
  swept against, and a teleport past a wall's middle comes out on the far side.
- **A walking character gets no early contact with a box edge** (`passes_over` in `solver.cpp`, fix of task A1, 2026-12-15): a speculative
  contact of a Character with the edge or corner of a static box below it is not solved while it is farther than the base `contact_margin`
  (0.02, Rapier's prediction distance) and the character moves at most half its radius in the tick (Rapier's threshold for CCD). The speed
  part of the margin made the solver turn a walking character up the edge's flat tangent plane one tick before the stepping saw the riser,
  so every riser slowed it (the Arena's stairs: about 2.5 m behind the Rust build; now within 0.02 m). Faces, level contacts and faster
  characters are solved as before; no golden changed.
- **Commands** (`retreat_engine_physics_cmd`, `install_physics_commands`): `PhysicsScene { World }`, system `physics.step` after the script
  line, `physics.spawn_box|spawn_wall|spawn_character|set_velocity|set_intangible|raycast`, `assert.ray_hit|ray_miss|ball_cast_hit|arc_hits`
  with the Rust ids and messages. Bodies are keyed by name in the world; no entities until P5. Checked by `scripts/verify/cpp_casts.cmds`.
- **Not here:** lag-compensated casts and `assert.lag_ray_hit` (N5); `PhysicsBody`, stepping and `assert.grounded`, teleport, `state.hash` and
  rollback wiring (P5). The movers are scanned one by one per cast (statics use the grid): revisit if casts show up with many movers.
- **Measured** (`retreat_engine_physics_bench`, 1000 moving + 1500 static bodies, 20 m casts, native / wasm under node): ray 90 / 78 casts per ms,
  ball 60 / 45, capsule 48 / 33, box 66 / 52, a 9-ray arc 21 / 16.

**Physics in the engine, task P5 (2026-12-13; an Opus advisor reviewed the contract and rollback design).** `retreat_engine_physics_app` replaces
P4's `retreat_engine_physics_cmd` (commands below keep their ids); the contract headers are in `retreat_engine_api` (`physics_body`,
`character_motion`, `intangible`, `retired`, `map_zones`, `physics_queries`, `physics_contract`, `rollback`), with the Rust names.
- **Bodies.** An entity with `PhysicsBody` and a unique `Name`, no parent, gets a body keyed by the name (so `rank_of` follows names); read once.
  A despawned entity's body is dropped. `PhysicsLink` holds the id; `PhysicsScene { World, bodies }` is the one resource.
- **Tick order (FixedUpdate):** script line, `input.actions`, `physics.lifecycle` (retire, purge, orphans, create in name order),
  `map_zone.systems` (game), `physics.zones`, `physics.control` (controllers), `physics.step` (intangibility, stepping, teleport then
  `PhysicsVelocitySet` then `PhysicsVelocityChange`, step, readback). `create_pending_bodies` is public for a client applying server state.
- **Static bodies are never removed while a snapshot may hold them:** the library flags them (`static_state`: intangible, disabled by map
  zone, retired) beside the shared static set; `release` (at purge, after the window) frees the name. Disabled and retired statics do not
  collide, cover no seams and are not cast against; `state.hash` covers disabled ones and skips retired ones.
- **Retirement:** `RemovePhysicsBody` / `RemoveNetEntity` add `RetiredEntity`; a moving body leaves the world at once (a restore brings it
  back); the entity is despawned `rollback_window_ticks` (512) + 1 later.
- **Rollback** (`snapshot.hpp`): `capture_physics` = a copy of the `World`, the body list (shared, immutable), the entities with a
  description, `SimulationRng`, the fixed tick and every component registered with `register_rollback_component<T>(world, id)` (`physics.*`
  ids for ours; a game registers its own simulation components, as the sandbox walker does). `restore_physics` despawns bodies spawned
  since and refuses, changing nothing, when one was despawned directly. Restore + replay gives the same `full_hash` (`rollback_test.cpp`).
- **Limits:** a released static keeps its slot and its flag entry for the life of the world (memory grows with every destroyed map piece on
  a long-running server); neighbours of a flagged box recompute their seam mask per contact.
- **Stepping** is a line-for-line port of `character_stepping.rs` over the library casts.
- **Hashes are new, not comparable with Rust** (plan section 3: C++ solver and layout): the `cpp_*` verify scripts and
  `Determinism.TheSceneHashIsTheSameOnEveryPreset` hold them.
- **Scripts:** `cpp_physics_boxes`, `cpp_stairs`, `cpp_character` (ports of the Rust ones; the sandbox has `sandbox_ground`, `sandbox_cube`
  and the walker demo without looks or combat).
- **Bodies are drawn** with a plain red mesh of their shape (`add_body_mesh`: the spawn commands; a client creating a replicated body
  calls it, N3). The renderer skips `RetiredEntity` and `HiddenByMapZone` entities.
- **Not here:** lag-compensated casts (N5); replication and prediction (N3); dynamic-vs-dynamic CCD (CCD covers fixed bodies only).
  Rust tests ported: `physics_commands.rs`, `physics_rollback.rs`, `map_zones.rs` (drawing cases excepted), `character_stepping.rs`.

## C++ renderer core

Migration task R1, 2026-12-12; it replaces the spike below, whose decisions (Dawn from vcpkg, WARP, DXC DLLs, present by shader) still hold. R2-R6 and U1 build on this.

**Three layers.** `retreat_engine_gpu`: the graphics interface. `retreat_engine_render` (`retreat::engine_render`): the pass graph, the frame and a proof scene; it sees only `GpuDevice`. `retreat_engine_platform`: the render host and commands.

**`GpuDevice` (gpu_device.hpp, gpu_types.hpp)** is one validating class over a thin `GpuBackend` (src/backend.hpp; WebGPU and WebGL2), so every rule is the same on both and tested with a fake backend on every target. Baseline: uniform buffers only (16 KB a binding, offsets multiples of 256), 4 bind groups, no base vertex or first instance (use byte offsets per vertex slot), MSAA 1 or 4 (attachments only). A wrong call does nothing, returns a null handle and is kept in `error()`, which the host checks every frame (it fails the script and exits). Handles carry a generation. `destroy` invalidates at once (and the bind groups, and for a layout the pipelines, that use the resource); the backend object is released by the next `end_frame`. A pass is submitted whole (`render(pass, draws)`). Device loss is reported, not recovered. Not checked: the vertex indices an indexed draw names.

**Shaders:** WGSL is the only source; `retreat_embed_shaders` (cmake/shaders.cmake, tools/gen_shaders.mjs) runs the `tint` host tool at configure time and writes a header per library: WGSL, GLSL ES 3.00, the declared bindings and the map from every GLSL uniform to its `@group/@binding`. Tint's libraries are not installed (no C++ reflection), so the map is made from Tint's naming and checked against `--dump-inspector-bindings`; any name or binding that does not resolve fails the build. A new shader is added to `engine_shaders()` in retreat_engine_render/tests/shader_compile_test.cpp (glslang compiles every GLSL; the scene on WARP proves the WGSL).

**Frame (renderer.hpp):** passes in declared order, checked by `RenderGraph::validate`, nothing reordered: `shadow` (2048 Depth32Float) -> `main` (4x MSAA, Depth24Plus, resolved into `scene_color`) -> `ui` (over `scene_color`, for U1), then `present`. A later task adds draws to a pass with `Renderer::add_draw`, or a node to the graph. `resize` recreates the surface-sized targets and bumps `graph().generation()`: whoever bound a target rebuilds its bind group then.

**Colour:** `scene_color` is `Rgba8UnormSrgb`: shaders read, blend and write linear values; the stored bytes are the sRGB picture (what `snapshot` reads). Colors from commands and files go through `srgb_to_linear`; color textures are `Rgba8UnormSrgb`. The screen is encoded in one place, `present.wgsl`. **For U1:** premultiplied sRGB vertex colors must be linearized as `linear(c / a) * a`, UI art loads as sRGB, and `panel_min_alpha` was tuned for linear blending, so the `ui` pass matches the Rust look. Mip levels average the stored values, as the Rust build's `.mip.png` (decided for parity).

**Fallback:** `?gpu=auto` uses WebGL2 when `navigator.gpu` is missing or no adapter or device is given; native creation gives up after 30 s.

**Scene look at run time (task R7).** A game sets these from any system; none needs the renderer.

| What | Set |
|---|---|
| Linear fog | component `DistanceFog{color, alpha, start, end}` on the camera entity (add, remove) |
| Exposure, saturation | component `ColorGrading{exposure, post_saturation}` on the camera entity |
| Background | resource `ClearColor{color}` (default Bevy's 43, 44, 47) |
| Ambient | resource `GlobalAmbientLight{color, brightness}` |
| Sun | component `DirectionalLight` (`illuminance`, `shadows`) |
| Lamps | component `PointLight` (`range`, `radius`, `shadows`) |

`scene_look.hpp` and `light.hpp`; colors are sRGB; the camera is the drawn one (first by name). The math and order
are Bevy 0.20's, in `graded` (`mesh_common.wgsl`): light (camera exposure applied) -> fog by distance from the eye
-> times 2^exposure -> TonyMcMapface -> saturation (Rec. 709 grey) -> dither. It covers every standard material
(lit, unlit, blended, instanced, skinned), not material shaders (as in Rust), the clear color or the UI. A camera
without the components runs the same math as before. Not ported: fog's sun scattering and other falloffs, hue,
temperature, tint and sectional grading. Commands `camera.set_fog|clear_fog|set_grading`, `render.clear_color`,
`light.set_ambient|set_intensity|set_shadows`; `scripts/verify/cpp_moods.cmds` draws the crawler's two moods.
Measured against a Rust build of the same script (RX 7600, 2026-12-16): native and WebGL2 within 4/255 a channel,
mean 0.1; WebGPU in the browser is pixel-identical to native.

**Commands:** `render.clear_color`, `render.test_cube on|off`, `render.test_scene on|off`, `render.test_instances <n>`, `render.resize <w> <h>`, `render.benchmark <frames>` (logs `perf-render-benchmark ... ms_per_frame=`; native waits for the GPU, a browser measures submission only). Scripts `cpp_snapshot.cmds` and `cpp_render.cmds` (gate `cpp_verify`, browser lanes WebGPU and WebGL2).

**Frame time** (RX 7600, 1280x720, release builds), 5000 instanced cubes / the field scene: native headless 0.23 / 0.27 ms per frame (GPU finished, PC busy with builds); browser CPU submission only, WebGPU 0.05 / 0.16 ms, WebGL2 0.75 / 0.97 ms. Spike R: native 0.10, WebGPU 0.11, WebGL2 0.32 ms for 5000 cubes without MSAA or a shadow pass. Sizes: native exe 9.9 MB plus the DXC DLLs, release wasm 0.6 MB.

**clang-cl dependencies** (adopted by task T2, 2026-12-13): see "C++ toolchain".

**Known limits:** read-back has no timeout natively; a canvas of fixed size (only the native window and `render.resize` resize); WebGL2 guarantees only 2048 px textures and nothing checks larger ones; `PendingCommandWork::abandon` drops all work, so any future asynchronous work must keep `epoch()` and stay silent when it changed (snapshots do).

## C++ renderer: instancing, prefabs and art streaming

Migration task R5, 2026-12-14. Port of the Rust prefabs, art zones, lean scene, art cache and `perf.*` (same ids, texts
and files). Two Opus advisor reviews.

- **Instancing** (`retreat_engine_render` `MeshScene`): draws batch by {cull, mesh, material}, in first-use order; model
  matrix, normal matrix and flags are a second vertex buffer, materials sit in one uniform buffer at 256 byte dynamic
  offsets. Same path on WebGPU and WebGL2 (no first instance, no storage buffers). Shadow casters batch by material only
  when not opaque. Blended meshes draw singly, far to near. The main pass culls by bounding sphere (`culling.hpp`).
  Skinned meshes use the same path: joints and weights are attributes 12 and 13 (third buffer), the palette stays at
  group 3, a batch also keys on the palette, and a posed mesh is never culled (its bounds are the bind pose's).
- **Prefabs** (`retreat_engine_assets` `prefab.hpp`): the Rust `.prefab.json` files unchanged. One file's placements
  share its load while held; a prefab entity keeps it, so `perf.assets prefabs=` counts distinct files. Shown when every
  model and texture is ready; parts are unnamed children. A replaced placeholder gets `HiddenByPrefab`.
- **Drawn or not** is the one rule `engine_api::is_drawn` (`drawn.hpp`): the entity and every parent carry none of
  `RetiredEntity`, `HiddenByMapZone`, `HiddenByPrefab`. Meshes and lights use it. A new hiding reason goes there.
- **Art zones** (`art_zones.hpp`): both hooks are required. While a required zone loads, `ArtLoadingHold` exists: the
  UI draws the loading screen above everything, `InputGate::hold_all` is set and a running script waits.
- **Streaming never stalls a frame:** natively one loader thread; in the browser at most 8 ms of import a frame and
  external textures are requests of their own. There is **no GPU upload budget** (decided: measured not needed).
- **Browser art cache:** `web/asset_cache.js` as the Rust page, installed before the app script; the version is
  `scripts/web/asset_version.mjs` (both builds). `licensed://` files are not cached (as Rust). A plain HTTP LAN page has
  no Cache Storage and downloads every time.
- **Lean scene** is the resource `LeanScene` for the game to read; `NothingDrawn` when there is no GPU (loads nothing).
- `build_web.mjs --cpp` takes `--assets` and `--licensed`.

**Measured** (RX 7600, 2026-12-14; Dungeon-Crawler's mines kit, 838 prefabs, 238 lamps, 1280x720):
- One view: 254 visible meshes in 93 draws; 1110 shadow casters in 270. `render.benchmark`, release: native 6.5 ms a
  frame (GPU finished), browser CPU submission WebGPU 4.5 ms, WebGL2 12.8 ms.
- Longest frame while the art streams in (browser release): under 50 ms on a first load. The one long frame is the very
  first (pipeline compile with a cold GPU cache: WebGPU 0.5 s, WebGL2 0.9 s); later loads stay under 130 ms.
- Art cache: first load 496 downloads (19.9 MB), later loads 0 downloads.
- Sandbox web release against `main` before it: wasm 5.35 to 5.48 MB (+135 KB), Brotli 1.51 to 1.53 MB (+29 KB).
- The pictures match the Rust references (native, WARP, both browser backends) except fog and color grading, which are
  not ported.
- **Seen once per attempt, not explained:** Chrome's renderer process crashed when a WebGL2 tab with the mines went to
  `about:blank` and straight back; a reload, or the same with a few seconds between, worked.

## C++ assets and mesh drawing

Migration task R2, 2026-12-13. `engine/retreat_engine_assets/` (`retreat::engine_assets`): glTF 2.0 (cgltf), PNG and JPEG (stb), the asset server, meshes and materials as components, `model.spawn` and `material.set_color|set_texture` (Rust ids, arguments and messages). `retreat_engine_render`'s `MeshScene` draws them. An Opus advisor reviewed the design.

- **Loading never blocks a frame.** `AssetBackend` (start, poll): natively one worker thread (native.cpp), in the browser `FetchingAssetBackend` (fetches `assets/<path>` with the page's `fetch`, then the files the model names; imports one asset a frame, which is a hitch for a large model since the web is single-threaded), `SyncAssetBackend` in tests. A load is `PendingCommandWork`; a model despawned while loading gives its wait back once (a ticket on the entity).
- **Cache** by normalized path, weak pointers only (an asset lives while something uses it); a texture file named by several models is one `TextureAsset` and one upload. Decoded pixels are dropped after upload.
- **One path rule, one folder (with the core's `asset_paths` / `AssetSource`):** natively `--assets <dir>`, else `assets/` beside the executable (`$RETREAT_ASSET_ROOT/assets`), for models, textures and sounds alike; the native worker thread reads the files itself. In the browser models and textures are fetched through the same `AssetSource` as sounds (`SourceFetcher`).
- **Entities** mirror Bevy's: model root -> `<model>/<scene>` -> nodes `<model>/<node>` -> one entity per primitive (`<mesh>.<material>`) with `MeshRenderer`. `GltfNode` keeps the file's node index for animation (R4). `World::set_parent` / `children_of` exist; `despawn` takes descendants. `Transform` / `GlobalTransform` propagate in PostUpdate (`transform.propagate`), before `render.systems`.
- **Copy on write:** meshes and materials are immutable; `material.*` gives each target its own material. A texture still loading or failed draws white.
- **Imported:** triangles with positions, normals (flat when missing), UV set 0, vertex colors, joints and weights; glb, external and data: buffers and images; samplers; base color, metallic and roughness factors, emissive (with `KHR_materials_emissive_strength`), alpha opaque/mask/blend, double sided. **Refused, naming file and node:** other required extensions, normal/occlusion/metallic-roughness textures, a second UV set, texture transforms, morph targets, Draco, lines and points. Tangents are not read. Skins and animations are imported too ("C++ animation"). All 534 models of the games and sandbox import (`RETREAT_ASSET_SCAN_DIRS`, the skipped test).
- **Textures over 2048 px** (WebGL2's limit, `max_texture_size`) are downscaled by dropping top mips, logged once per load; `GpuDevice` refuses larger sampled textures (render targets are not limited). Every texture gets mips (Rust: only `.mip.png`).
- **Order:** blended draws go after opaque ones, far to near. A proof scene replaces the world's picture while on. Shading is in "C++ lighting and cameras".
- **Read-back timeout** (native): 30 s (`DeviceRequest::read_timeout_ms`), reported in `Pixels::error` and by `snapshot`; the callback runs exactly once.
  A read given up on is unmapped and its aborted map collected at once, so no callback is left for Dawn to run while the
  device is torn down (2026-12-16; it did before: `GpuDevice::reads_in_flight`; its test was removed by Q4a, see
  "Rules without a fast test"). `render.benchmark` fails when its wait fails.
- **Not here:** texture hot reload and `texture.wait_for_reload` (R6), animation (R4). Prefabs and `licensed://`: see "instancing, prefabs and art streaming".

## C++ lighting and cameras

Migration task R3, 2026-12-13. Port of Bevy 0.20's standard lighting as the Rust build shows it; the sandbox, camera
and model pictures match the Rust references to the eye. An Opus advisor reviewed the shadow design.

**Contract (`retreat_engine_api`).** `game_camera.hpp` (`GameCamera`, `active_camera`: the first by name is drawn with
and listened from; none draws no world), `light.hpp` (`DirectionalLight`, `PointLight`, the resource
`GlobalAmbientLight`; units are Bevy's, so games keep their numbers), `render_smoothing.hpp` (`DrawnPose`,
`RenderSmoothing`, `RemoteInterpolation`, `DrawnPast`). `audio.listener` is gone.

**Commands (`retreat_engine_core`, `view_install.hpp`; no GPU needed).** The Rust `camera.*` and `render.smooth` /
`assert.drawn_position`; `light.*` are C++ only. `camera.sync` writes each camera's `Transform` in PostUpdate.

**Smoothing** swaps the drawn pose into `Transform` around transform propagation and puts the simulation pose back, so
simulation state never sees it. Task N3 calls `poses_before_correction` / `absorb_correction` around a replay and
fills `DrawnPast`. `motion.record` / `assert.motion_even` are in `motion_record.hpp` (task S).

**Drawing (`retreat_engine_render`).** `lighting.hpp` is pure (lamp picking, cascade bounds); `shadows.cpp` owns the
atlases and renders them with `GpuDevice::render` before the frame's passes; `scene_mesh.wgsl` lights and tonemaps.
- Shadow depth is **reversed** (1 nearest the light, cleared to 0, `GreaterEqual`); bias is applied by the receiver
  (Bevy's numbers), never by the rasterizer.
- Sun: one shadowed sun (the first by name). Four cascades of 2048 to 150 m in a 4096 atlas on WebGPU, one on WebGL2.
  Casters nearer the sun than a cascade are flattened onto it (`frag_depth`). Castano 13 filter.
- Lamps: 64 drawn (nearest in view), 2 shadowed, six 1024 faces each in one atlas (3x2 or 4x3, so up to 4096x3072:
  render targets may exceed WebGL2's guaranteed 2048, real contexts allow it). 8 tap Gaussian.
- The atlas has no texture array or cube map (the GPU interface has neither); the shader picks the tile per tap.
- Tonemapping is TonyMcMapface in the mesh shader (LUT built into a header at configure time, `tools/gen_tonemap.mjs`)
  with deband dither; emissive is not scaled by exposure.
- `MeshRenderer::casts_shadow` / `receives_shadow` (for R6's glowing discs and crystals). No caster culling yet.
- The proof scene (`render.test_scene`) keeps its own lighting and the graph's `shadow` pass.

**Left for later:** a second shadowed sun; caster and cascade culling when a game's scene shows the cost.

## C++ animation, skinning and outfits

Migration task R4, 2026-12-14. Ports "Animation" and "Outfits" above (same command ids, messages, contract names);
`animation`, `skinned_layers` and `outfit` pictures match the Rust references to the eye on D3D12, WARP, WebGPU
and WebGL2. Two Opus advisor reviews.

**Where.** Contract: `animation_playback.hpp` (`AnimationPlayback`, `ClipPlayback`, `AnimationSetup`, `BoneMask`),
`character_visual.hpp` (`CharacterVisual`, `CharacterOutfit`, `VisualAttachment`, `AttachmentMount`). Library
`retreat_engine_animation`: `pose.hpp` (pure sampling and blending), `animation.cpp` (rigs, `animation.*`),
`character.cpp` (`visual.*` for characters and outfits). Joints are ordinary entities: clips write their `Transform`,
so attachments follow by parenting and no renderer state is animated.

**Playback.** The engine owns clip times (FixedUpdate, plus the overstep when drawing); pose = f(tick), render-only,
`state.hash` unchanged. Blending follows Bevy: a weighted running average per node (quaternions normalized along the
shorter arc), a masked layer replacing its share; a property no clip moves is left alone (never blended with the rest
pose) and zero weights write nothing. A clip's duration ignores single-key channels. Crossfades are a module's
changing weights. One difference: C++ holds the script while a `clips_from` file loads (pending work), Rust did not.

**Skinning is on the GPU** (vertex shader). A palette of at most 256 matrices per mesh
(`max_skin_joints`, one 16 KB uniform block, the WebGL2 minimum), bound by dynamic offset at group 3 and shared by the
main and shadow passes; matrices are relative to the entity that places the mesh, the model root (`joint_palette`), normals use the cofactor matrix
times the sign of the determinant. Meshes with the same skin and placement share one palette. Shader variants are
concatenated parts (`name=a.wgsl+b.wgsl`, `retreat_embed_shaders`). A file with more joints is refused at import.

**Outfits.** A skinned piece takes the character's joints of the same glTF names (its own skeleton stays unposed); a
rigid piece is re-parented onto the named joint. A piece is hidden (`HiddenByOutfit`) until bound.

**Cost** (RX 7600, 1280x720, release, the sandbox's human running, `render.benchmark 2000`): 0.61 ms a frame with no
character, 0.63 with 1, 1.85 with 20, 4.24 with 50 (about 0.07 ms a character, palettes and shadows included). Browser, same scene: WebGPU 5.5 ms with 50 (CPU submission only); WebGL2
2.2 / 2.4 / 11.3 / 16.8 ms with 0 / 1 / 20 / 50, so about 0.3 ms a character there. Not profiled; suspect ANGLE's
D3D11 path for the 16 KB palette ranges. Measure that first if a game shows many characters.

Web release of the sandbox: wasm +228 KB (+41 KB Brotli) over the build without it, JS unchanged.

**Limits.** No animation events, no morph targets, no skinned bounds (nothing is culled yet).

## C++ renderer

Migration task R (the spike, 2026-12-11) in `engine/spikes/render/`: throwaway, for task R1 to lift (in `engine/spikes/`, not the task file's top-level `spikes/`, so it builds with the engine presets; top-level builds only). One lit textured mesh (Fox, unskinned) and one custom WGSL material draw the same on WebGPU natively (Dawn, D3D12), WebGPU in the browser and WebGL2 (`?gpu=webgl2`, and by itself when there is no WebGPU adapter).

**Run:** `node scripts/cpp/cpp.mjs build native-release`, then `engine/build/native-release/spikes/render/retreat_spike_render [--headless] [--software] [--png f] [--instances n] [--frames n] [--time s]`. Browser: `build web-release`, then `node engine/spikes/render/web/shot.mjs engine/build/web-release/spikes/render out.png [--query gpu=webgl2] [--renderer swiftshader] [--no-webgpu-adapter]`.

**Decisions**

- **Dawn and Tint come from vcpkg**, as an overlay port (CoreSDK `cpp/cmake/vcpkg-ports/dawn`: the baseline's port plus `-DTINT_BUILD_GLSL_WRITER=ON`). The stock port has no GLSL writer. vcpkg builds Dawn once per PC and CI cache; FetchContent would rebuild it in every worktree, and prebuilt Dawn is `/MD` without the GLSL writer. Raising the vcpkg pin means copying the new port and re-adding the line (an overlay silently wins over the baseline; `toolchain.test.mjs` fails until they match). Every engine preset installs Dawn and SDL3 from now on (about 1.9 GB per `vcpkg_installed` folder, native and web).
- `emdawnwebgpu` comes from the same Dawn, not Emscripten's built-in port, so both targets use one `webgpu.h`. `tint` is a host tool (`dawn[tint-tools]` host dependency); SDL3, cgltf, stb and glm are vcpkg ports too.
- **One `GpuDevice` interface** (`gpu_device.hpp`), creation asynchronous (the browser requires it), WGSL the only shader source.
- **WebGL2 shaders:** Tint writes GLSL ES **3.10**; `glsl_es300.cpp` rewrites it to 3.00 (version line, `binding` and interstage `location` qualifiers; uniform block bindings are set from code). Tint also flips `gl_Position.y`, so the backend uses clockwise front faces, renders offscreen and flips in the present blit.
- **Software rendering natively is WARP**, picked through `dawn::native` adapter enumeration: `forceFallbackAdapter` finds nothing on D3D12.
- `dxcompiler.dll` and `dxil.dll` ship beside every native executable (Dawn loads them at run time).

**Numbers** (12-thread PC, RX 7600, 1280x720, release; the spike is a fraction of an engine, so compare sizes and times as lower bounds)

| | C++ spike | Bevy sandbox today |
|---|---|---|
| Native exe | 9.6 MB + 19.5 MB DXC DLLs | 114.8 MB |
| Wasm (+ JS), Brotli | 519 KB (+147 KB), 230 KB | 30.2 MB, 6.9 MB |
| Native start, headless: whole process (WARP: about 1 s) | 0.6-0.9 s | 1.2-1.3 s |
| Browser start | WebGPU 0.9-1.2 s, WebGL2 0.3-0.5 s | 5.3-5.6 s |
| Frame, 5000 instanced cubes | native 0.10 ms, WebGPU 0.11 ms, WebGL2 0.32 ms | 5.4 ms |

How measured: Bevy `target/release/retreat_sandbox --headless --commands <script>` (a `snapshot` and `quit`; frame time `perf.frame_time` over a scene of `visual.set_box` cubes), web `build_web.mjs --release --assets sandbox/assets --no-scripts` timed from page open to script passed; the spike's start is its first frame read back, its frame time `--frames` offscreen frames. The frame times are not like for like: Bevy does PBR, shadows and per-entity work; the spike is one draw call and one light. Dawn's first build took 15 minutes (beside a Rust release build), the first configure 28 minutes in all; later presets and worktrees take it from vcpkg's binary cache. `engine/build/` was 2.3 GB after `native-debug`.

**Risks and what R1 must do**

- `GpuDevice` cannot destroy resources and has no mipmaps, multisampling, blending, several passes' attachments, dynamic offsets, indexed draws, a second bind group, non-float vertex formats, or (WebGL2) depth textures to sample for shadows. Design those before lifting it.
- Present with a full-screen pass, not a texture copy (the copy needs the surface in the offscreen format).
- Test the GLSL rewrite on every new shader feature; a shader that only runs on WebGPU is a bug under the WebGL2 baseline. A missing sampler or uniform block name is skipped silently (`bind_samplers` guesses Tint's combined-sampler names): fail loudly, or take the binding info from Tint's library API.
- Colour space: only `lit.wgsl` encodes to sRGB; `stripes.wgsl` writes raw values. Convert in one stated place.
- clang-tidy skips files that are not compiled natively (`main_web.cpp`, `webgl2_device.cpp`): lint them from a web compile database.
- Not proven: SDL3 on the web (the page uses the canvas directly, and task U needs SDL3 input there), a fallback when `navigator.gpu` is missing or `requestDevice` fails, skinning and the file's normals (the Fox uses face normals). Native device creation waits without a timeout.
- On the web a surface claims the canvas: create it only after the device exists, or the WebGL2 fallback gets no context.
- The browser runner needs separate SwiftShader flags for a WebGPU adapter (`--enable-unsafe-webgpu --use-webgpu-adapter=swiftshader`); they do not combine with ANGLE's SwiftShader flags. Once, with the shared launcher's tree kill, Chrome processes survived and kept profiles locked (not investigated); closing through DevTools (`Browser.close`) did not leave any.
- CI builds Dawn on a cold vcpkg cache (long; not yet seen run). vcpkg's own builds do not go through sccache; its binary cache is what avoids rebuilds.
- vcpkg holds one lock per PC, and every reconfigure runs `vcpkg install`: parallel sessions wait for each other.

## C++ visual primitives and shader materials

Task R6, 2026-12-14. The Rust visuals ("Looks and smoothing", "Hit flash", "Ground discs", "Ground rectangles", "Crystal shards",
"Shader materials", "Shader hot reload") with the same component names, command ids and messages. An Opus advisor reviewed the design.

- **Contract** (`retreat_engine_api`): `visuals.hpp`, `visual_effects.hpp`. **Engine:** `retreat_engine_visuals` (`install_visuals(app, draws)`;
  systems in set `visuals.apply`). Character visuals, outfits and their commands are R4's.
- **Hiding** (`HideVisuals`) never writes anything on the entity: it is one of the reasons in `engine_api::is_drawn` (drawn.hpp), so the
  entity, its descendants and their lights are left out.
- **Instancing:** a material shader draw is batched like the others, per shader; it gets the same vertex, instance and skin buffers.
- **Shader material** = one WGSL file under `assets/shaders/` defining `fn material_color(in: VertexOutput) -> vec4<f32>` (linear, drawn
  as is: not tonemapped or lit, as in Rust) plus its own uniforms in group 2. The build appends `mesh_common.wgsl` (frame with `time`,
  object, `VertexOutput`), a vertex part and `material_prelude.wgsl` (`fs_main`) after the file, so compiler line numbers are its own, and
  builds it twice (static and skinned). An app embeds it with `retreat_embed_material_shader(target namespace header name file)` and
  registers it with `register_shader_material(app, name, ShaderMaterialDesc{path, source, skinned, uniforms})` (see
  `retreat_engine_sandbox/src/stripes.cpp`). Opaque only. A new shader feature must run on WebGL2 too.
- **`shader.apply`** holds the script until the pipelines are ready. A compile error fails it naming `shaders/<file>:<line>:` and what to do,
  and the rest of the scene keeps drawing. Pipelines are compiled with `create_checked_pipeline` / `pipeline_status`; a pipeline that is not
  ready is never recorded in a pass.
- **Hot reload** (native only, as in Rust; a browser build needs a rebuild): shader files and textures beside the executable are polled every
  15 frames and reloaded once their size and time are the same in two polls. A broken edit keeps the last good picture. A new or changed
  uniform or binding needs a rebuild (no runtime reflection). `texture.wait_for_reload <path>` as in Rust.
- **Not here:** `visual.spawn_prop` makes a named entity with `Transform` and `NetPose` (synced on a server). Custom materials
  have no textures.
- **Cost** (RX 7600, release, against the commit before): `render.benchmark 2000` with 60 foxes 1.3 to 1.6 ms a frame both
  before and after (noise); web-release +34 KB Brotli wasm (1.51 to 1.54 MB), +0.5 KB JS.

## C++ network transport

Decided by task N, 2026-12-11: **WebRTC data channels**: libdatachannel natively (vcpkg port), the browser's own `RTCPeerConnection` through `EM_JS` on the web. The plan's recommendation holds, with the weakness under loss below. Spike: `engine/spikes/net/` (standalone project; `node engine/spikes/net/spike.mjs`, then `node engine/spikes/net/run.mjs`; set `SPIKE_ADDRESS` if the LAN address is not found).

### The library (task N1, 2026-12-12): `engine/retreat_engine_net/`

Namespace `retreat::engine_net`. It replaces the spike; where it differs from the notes below, this list wins.

- **Interfaces** (`transport.hpp`): `ServerTransport` / `ClientTransport` as in Rust (non-blocking `poll` and `send`, connection ids, events connected / packet / disconnected with a `CloseReason`, `disconnect`, `close`, `DeferredClientTransport`). After `disconnect(id)` nothing more is reported about that id. `unreliable_backlogged` is checked once per broadcast; `send` returns `Sent`, `NotConnected` or `TooLarge`; `stats()` counts bytes, oversize sends and dropped receives.
- **Channels are named by delivery**, not by content: `Unreliable` (unordered, `maxPacketLifeTime` 100 ms) and `Reliable` (ordered). **N2-N5 send what the Rust build sent over datagrams (Hello, Input, Timing, State) on `Unreliable`**; its resend rules already assume loss.
- **Message limits** (`max_message_bytes`, the one source): unreliable 1150 bytes (one SCTP packet; a fragmented message is lost if any fragment is, spike N; state chunks stay at 1100 of payload), reliable 64 KiB. A bigger send is refused and counted; a bigger reliable receive closes the connection. Queued receives are bounded: 4 MiB of reliable messages a connection, and 16 messages / 64 KiB before both channels are open.
- **Wire** (`wire.hpp`): one version byte (`wire_version` 14, the Rust build's 13 plus one: the encodings differ; task N3 raised it to 15, see "C++ network replication and prediction", and N4 to 16), then fixed field order; integers as varints (signed zigzag), `f32` as 4 little-endian bytes, strings UTF-8 with a length. Overlong varints, booleans other than 0/1, invalid UTF-8, lengths beyond the message and leftover bytes are errors naming the field and offset. Message types arrive with N2-N5.
- **Stale state** (`state_gate.hpp`, `NewestTickGate`): a receiver applies only a tick newer than the newest it has applied. A transport can deliver queued state seconds late after an outage. N3 folds this into its state assembler (which keeps chunks per tick).
- **Liveness** (`liveness.hpp`): a single 0 byte on the unreliable channel after 500 ms of quiet (swallowed by the transport, so no game message may be that byte: `wire_version` is never 0); 30 s of silence closes (`idle_timeout_ms`), and a gap in our own polling is not counted as their silence. SCTP: `maxRetransmitAttempts` 30, `maxRetransmitTimeout` 2000 ms.
- **Signaling is separate from the transport:** `WebRtcServer::accept_offer(sdp)` (any thread) returns the answer; `SignalingHttpServer` serves it as `POST /rtc` (plain HTTP, 16 KiB offers, only `Content-Type: application/sdp`, so another web page cannot post one without a preflight that is never granted; optional static `web_root`; destroy it before the `WebRtcServer`). The native client signals over `http://` only (no TLS in the build: N6 must add it for a relay on an https website). The server limits connections (64), pending handshakes (16) and handshake time (10 s); a client told the server is busy (503) asks again until its handshake times out, so many players joining at once all get in. One UDP port for all clients. **Task N6 decided the LAN server serves page and signaling over plain HTTP** (this replaces "the LAN server keeps serving the page over HTTPS" below): such a LAN page is not a secure context, so it gets WebGL2 and no art cache.
- **Platforms:** native `peer.cpp`, `webrtc_server.cpp`, `webrtc_client.cpp` (libdatachannel, cpp-httplib); `web_client.cpp` is the only Emscripten file (the browser's `RTCPeerConnection` through `EM_JS`). `EM_JS` does nothing under node, so only the browser gate proves the web client.
- **Nothing in a join has a short fixed wait, and the server holds its UDP port from `start`** (2026-12-13, after a
  queue flake): the queue runs tests at below-normal priority, so a test can stall for seconds. The WebRTC tests wait
  60 s (a wait returns when done); the client asks again after a failed connect or a 503 until its handshake times
  out; the server binds the port in `start` (`IceUdpMuxListener`), so no other process can take it before the first
  join, and a taken port is a start error.
- **Loopback** (`loopback.hpp`, `simulated_link.hpp`): the in-process network of the harness tests, with latency, jitter and loss in ticks and a seeded `RetreatRng`; the reliable channel keeps order and turns loss into delay; `set_down` is an outage.
- **Proof:** `retreat_engine_net_test` (wire, loopback, stale rule under a 20 s outage, liveness, and natively real WebRTC on 127.0.0.1) and the gate `cpp_net` (`node scripts/verify/cpp_net.mjs`, timing pool): the probe server with native and browser clients on 127.0.0.1 (and the LAN address when `RETREAT_LAN_ADDRESS` is set: Windows Firewall blocks an exe nobody allowed, such as the check queue's), 3% and 10% loss, a 15 s outage, 32 clients.
- **Measured with the library** (`cpp_net`, 12-thread PC, Chrome on the GPU, one run, 20 s at 1100 B 64/s plus 200 B 4/s, 50 ms added round trip under loss; spike N in brackets): clean, localhost and LAN, native and browser: nothing lost, unreliable p95 4 to 12 ms. 3% loss each way, unreliable p95 native 94-117 ms (spike 90-145), browser 134 ms. 10% loss, native p95 153 to 497 ms with 13% not echoed (spike 160-290), browser 211 ms and 12% (the spike's Chrome run, with more control traffic, was 800 ms and 30%). A 15 s outage survives; the first state after it arrives is about 15 s old, a fresh one within 3 s, and reliable messages all arrive. **Longer is not guaranteed:** ICE consent freshness (RFC 7675; libjuice and browsers) ends a connection 30 s after its last answered check, and checks go out every 4-6 s, so a 20 s outage survived some runs and failed one. About 18 s is the safe limit; beyond it a game must reconnect. 32 clients on one server: 40960 of 40960 unreliable and 2560 of 2560 reliable, p95 4 to 34 ms.
- **Licenses to credit in a shipped build:** libdatachannel and libjuice (MPL-2.0), usrsctp (BSD), OpenSSL (Apache-2.0), cpp-httplib (MIT).
- **Not done:** whether libdatachannel bounds the reassembly of one incoming message is not verified; `sendBufferSize` not tuned; web send counters; the send budget and N6's website relay; no second device, Firefox or Safari.

**QUICHE rejected** (read, not built): Bazel only, no Windows support, no vcpkg port, needs abseil, BoringSSL, protobuf and more. The other C/C++ WebTransport servers are immature or missing from vcpkg. If WebTransport is ever needed, the route is msquic (in vcpkg, has BBR) plus our own HTTP/3 session layer, so the transport stays behind `ServerTransport` / `ClientTransport` interfaces as in Rust.

**Measured** (12-thread PC, over its LAN address, Chrome on the GPU; no second device, no Firefox, Safari or Linux; loss added by the spike's UDP proxy, no bandwidth limit; echo, so times are round trips; one or two runs of 20-30 s each, so treat single numbers as rough):
- **Clean link:** p50 0.3-0.6 ms, p99 at most 2.3 ms, nothing lost, native and browser, 1100 and 2000 B at 64/s each way on both channels. Offer to open channel 25-200 ms (the browser client's own `setup_ms` of about 3 s is the headless page's first main-loop tick, not the transport).
- **32 clients, one process, one UDP port** (`enableIceUdpMux`): 40960 of 40960 on both channels, p99 0.8 ms, server 30 MB, 0.25-0.45 CPU-seconds in 15-20 s. Not measured with loss.
- **Random loss at the engine's rate** (state 1100 B at 64/s, control 200 B at 4/s, 50 ms round trip), state p95 ms: today's WebTransport (wtransport/quinn, Cubic; a scratch Rust helper, not committed) 1% 64, 3% 81, 5% 174, 10% 330. libdatachannel with `maxRetransmits=0`: 66, 92, 97, **1159**. With `maxPacketLifeTime=100`, native, several runs: 3% 90-145, 10% 160-290. **Chrome at 10% was much worse** (one run, with control at 64/s instead of 4: state p95 800 ms, 30% lost, control p99 2.5 s). quinn with BBR is better still (10% 167).
- **Twice the engine's rate** (both channels 1100 B at 64/s), 3% loss, state p95: `maxRetransmits=0` 684 ms, lifetime 100 ms 332 ms, quinn Cubic 293 ms, quinn BBR 82 ms. usrsctp's congestion control cannot be replaced with anything better (HTCP was far worse), At 10% loss twice the rate collapses even with the lifetime (state p50 4 s, p95 6.7 s, 35% not back). So **bandwidth is the thing to protect**.
- **Burst loss** (runs of 4, 2% and 5%): both transports are bad and noisy (state p95 0.4-4 s for either, in runs with the scratch quinn helper); no clear winner. State went silent for about 1.5 s repeatedly, even at 2% (looks like SCTP retransmit timeouts).
- **Handshake under loss:** usually under 0.5 s with a 50 ms round trip, 1-2 s sometimes; 8 s seen once at 5% burst loss (matters for join timeouts).
- **Control under heavy loss** is late, not lost: p99 1-2.5 s at burst or 10% loss, up to 7 s at twice the rate (messages "lost" in a run's output were still queued when it ended). One-shot events can be that late.
- **Outage:** with default settings 3 s survives and 8 s kills the connection. With `maxRetransmitAttempts=30`, `maxRetransmitTimeout=2000 ms`: 8 s and 20 s survive. Messages queued in an outage arrive late (state up to 20 s old after a 20 s outage): **the 100 ms lifetime does not bound staleness**, nor does skipping on `bufferedAmount`, which does not see usrsctp's own send buffer.
- **Close:** a clean `close()` is seen by the server within 1 ms. A killed client is noticed after about 19-28 s. A new client connects at once either way.
- **Build:** clean vcpkg install 150 s (OpenSSL 108 s, libdatachannel 18 s; also usrsctp, libjuice, plog, nlohmann-json). Spike server and client about 7.1 MB each (release, static, with OpenSSL). The web build has **no dependency**: 28 KB wasm for the test.

**Connection setup.** One HTTP request: the client sends its offer (`POST /rtc`, no candidates; it does not wait for gathering) and gets the answer with the server's host candidates and DTLS fingerprint. No trickle, STUN or TURN. The server learns the client's address from the client's first check. The client creates both channels: `state` (`ordered: false`, `maxPacketLifeTime: 100`) and `control` (reliable, ordered).

**Pages and certificates.**
- WebRTC needs no certificate and no hash. A plain-HTTP LAN page connects, but it is not a secure context: **no WebGPU and no Cache Storage** (measured). So the LAN server keeps serving the page over HTTPS with a self-signed certificate (one warning, as today), and signaling is a same-origin `POST /rtc`.
- A page on the website cannot post to a game server with a self-signed certificate. **Recommended: the website relays signaling** (a same-origin route that forwards the offer to the game server); the alternative is a trusted certificate on every game server. The offer file `retreat-server.json` then holds `{"signaling": "<path or https URL>"}` instead of port and certificate hash. This is a Retreat-Website change (task A2) to confirm before task N6.
- A public website reaching a **LAN** address is subject to Chrome's Local Network Access prompt (WebSocket and WebTransport now, WebRTC announced). Not tested here.
- Whoever carries the signaling can replace the DTLS fingerprint, so signaling must be HTTPS wherever the network is not trusted.

**Tasks N1 and N6 must:**
- `state`: lifetime 100 ms; skip a broadcast when `bufferedAmount` still holds the previous one; judge age by tick on receipt; try a small `sendBufferSize`; keep each message at most 1100 B (a fragmented message is lost if any fragment is); keep discarding old ticks (messages can arrive late and out of order).
- Keep the send budget, and shrink it when measured state age or round trips rise (not from `bufferedAmount` alone).
- Set `maxRetransmitAttempts=30`, `maxRetransmitTimeout=2000`. Add an app heartbeat with its own timeout of a few seconds (longer than the 1.5 s burst stalls); close the connection on `quit`.
- One UDP port for all clients; `bindAddress` for loopback-only runs (works with `127.0.0.1`; without it the candidates are the network cards' addresses). Internet servers behind NAT need the announced address and port rewritten in the answer. A network that blocks UDP cannot play (no TURN).
- Signaling endpoint: size and time limits, a limit on pending handshakes (DTLS costs CPU) in addition to `ServerLimits`, CORS only for the configured site.
- Add a loss, burst and outage check against a bound as a local gate, besides the in-process loopback transport.
- Credit libdatachannel and libjuice (MPL-2.0 in the installed versions), usrsctp (BSD), OpenSSL (Apache-2.0).
- Toolchain fix for the pooled-string crash: already done by T (`/GF-`, "Compile rules and why"); nothing to add in N1.

**The server dropped browser clients under packet loss (found by task U3, fixed 2026-12-13).** usrsctp 0.9.5.0 (the server, through libdatachannel) rejected a valid fragmented, partly abandoned message sequence (`Illegal message sequence, missing end for MID`, seen in the browser as `sctp-failure` cause 12) and aborted the association: 4 of 40 runs of `cpp_net`'s browser case at 10% loss, independent of load. Fixed by CoreSDK's usrsctp overlay port (upstream commit 1330843; why and when to drop it: its `README.md`); 0 of 40 with it. `cpp_net` runs on the net paths only (not `engine/CMakeLists.txt`, the presets or `coresdk.pin`), so **a pin bump that changes a transport dependency runs `--only cpp_net` by hand**. Its failure line names the connection error.

## C++ network core

Task N2, 2026-12-13: the Rust server and client core on N1's transport. Library `retreat_engine_netcore`
(`engine/retreat_engine_netcore/`, `retreat::engine_netcore`); the contract names are in `retreat_engine_api`
(`net.hpp`, `tick_messages.hpp`). Opus advisor reviewed the design. Added later: state replication, prediction and
correction (N3), pacing and tick time (N5), the website relay and platform identity (N6), bots.

- **Systems.** Server: `net.server_before_tick` (FixedFirst, in set `net.receive_systems`) and
  `net.server_after_tick` (FixedLast). Client: `net.client_receive` (**PreUpdate**, outside the ticks, so N3 can
  replay from there; `run_fixed_tick` refuses nesting), `net.client_before_tick`, `net.client_after_tick`.
  `net.publish_messages` (FixedFirst) publishes `TickMessages<NetClientJoined|Left|Rejoined>`: readable for exactly
  one tick.
- **All protocol messages travel on the unreliable channel** except `Goodbye`; a client packet on the reliable one
  is a violation. Wire types: `messages.hpp`. `ServerLimits::max_connections` also sets the WebRTC server's.
- **Goodbye replaces Rust's "no Deny message".** The server says why before it closes a connection (replaced,
  kicked, denied, server full, join timeout); that client goes `NetLink::Lost` and never retries.
- **Outage (decided).** A joined connection that ends without a Goodbye is reconnected with the same token for 3840
  ticks, an attempt every 128 while it cannot connect; an attempt that connects and is closed before its Welcome
  ends it. `Hello::resume_of` names the old client id, so a late reconnect never takes over a newer login. The
  server announces `NetClientRejoined`; the client's tick jumps again; unacknowledged inputs are dropped (the Rust
  build lost the player outright). `NetConnectionState.joins` rises at each join: **N3 resets its history on it**.
  A client that never joined does not retry. **With the default `AcceptEveryone` check a reconnect is a new
  player** (`guest-<connection id>`): no `NetClientRejoined`, and the dead connection stays until it times out; a
  game that needs rejoins sets a token-based check.
- **Quit** closes the client's connection (`engine_core` `QuitHooks`, run by `quit`).
- **Identity.** `NetIdentityCheck::check` returns allow, deny or pending; `forget(connection)` tells a check a
  connection is gone. **N6's platform check must remember accepted token to player** (platform tokens are
  single-use, and a reconnect sends the same one).
- **Records:** `install_client` calls `remove_record_store`.
- **Harness** (`harness.hpp`, part of the library so modules can test with it): each step advances the network, the
  server's PreUpdate and tick, then each client's.
- **Commands** (every app): `net.send`, `net.identify`, `net.status`, `net.stats`, `assert.net_joined|net_clients|
  net_player|net_bytes_below|net_late_inputs_at_most|net_refusals_at_most`. `net.states`, `net.bodies`,
  `net.remove`, `assert.net_corrections_at_most` come with N3; `net.tick_time`, `assert.net_input_wait_at_most` with
  N5.
- **Launch.** `--server <port>`: WebRTC on that UDP port and `POST /rtc` on the same TCP port, **plain HTTP**;
  `--serve-web <dir>` serves page and signaling on the web port instead (N6's decision: such a LAN page is not a
  secure context, so WebGL2). `--connect http://host:port` natively; the page takes `?connect=` (empty: its own
  origin, the only one the server answers). `--cert-hash` is refused. A `--connect` client's margin is 6 ticks, as
  Rust (2 gave 24 late inputs in one localhost run). The LAN address is not detected: `--lan-address` or the
  printed placeholder (N6). `--bots`: "C++ bots and server send cost".
- **Proof.** `retreat_engine_netcore_test` (ports of the join, input, identity, limits and rejoin cases of
  `tests/engine/net_*.rs`, 20 s outage, quit) and the gate `cpp_net_game` (`scripts/verify/cpp_net_game.mjs`):
  server, native client and browser client on 127.0.0.1. Measured 2026-12-13 (RX 7600, debug builds, three runs):
  round trip 1 tick, 0 late inputs, 0 refusals; per client about 0.4 KB/s up and 0.23 KB/s down with no state.

## C++ network replication and prediction

Task N3, 2026-12-14: the Rust replication, rollback, predicted spawns and bodyless poses on N2's sessions. Where this
differs from the Rust bullets above ("Networking", "Module state", "Predicted spawns", "Bodyless motion"), this wins.

**Where.** `retreat_engine_api`: `net_state.hpp` (`register_net_state<T>`, `NetValue`), `net_pose.hpp`,
`predicted_spawn.hpp`, `byte_io.hpp` (moved from the transport). `retreat_engine_netcore`: `state_delta.hpp` (pure
delta encoder and assembler), `replicated.hpp` (World <-> state), `client.cpp` (prediction, correction, view time).
Every networked machine installs `install_physics_app` before the client or server.

**What a module writes.** A component with `static constexpr NetStateInfo net{"module.thing"}` and
`static void net_fields(self, field)`, then `register_net_state<T>(world)`: it is rolled back, sent, predicted and
hashed. An optional `net_matches` loosens equality (default: equal encoded bytes). The Rust rules hold (unique Name,
change only in commands or FixedUpdate, remove with `RemoveNetEntity`, skip `RetiredEntity`). The key on every
machine is the entity's name. Engine values: `engine.pose` (copied into `Transform` by `net.pose_sync` in FixedLast
and after a correction), `engine.character_stepping`, `engine.character_ground`, `engine.intangible`.

**Prediction.** The client keeps per tick {physics snapshot, replicated state, inputs}, 512 ticks. A newer server
state that does not match the history at its tick restores that snapshot, applies the server's values and replays
with `TickKind::Replay` and `NetReplaying` set (one-shot effects, scripts and clip time skip those); lines modules
queue during a replay are set aside. A kept contact cache is dropped only when a correction moves a body more than
2 cm. A refused restore (an entity despawned directly) clears the history and takes the server's state
(`ClientStats::refused_rollbacks`). Two sleeping bodies must be bit-equal, else `state.hash` would differ for good.

**`state.hash` includes replicated values** (entity, id, version, data) after the bodies. The scene hashes of
`cpp_character`, `cpp_stairs` and `stepping_test` were re-recorded for this (stepping and ground are now values).

**Wire, version 16** (Rust 13, N2 14, N3 15). Same messages as Rust; the encoding is the fixed layout of
"C++ network transport", not postcard.

| Message | Rust (13) | C++ (16) |
|---|---|---|
| Hello | nonce, token | nonce (u64), token, resume_of (N2) |
| Input | tick, newest, entries{seq, tick, lines}, full_wanted | same |
| Welcome | nonce, client_id, tick | same |
| Timing | slack, oldest_tick | same (version 17) |
| Goodbye | none | reason (N2) |
| State | tick, input_tick, inputs_received, full, roster, chunk, chunks, bodies, states, removed, deferred | tick, input_tick, inputs_received, full, roster, chunk, chunks, removed, deferred, bodies, values |
| Body | name, shape and synced kinds when new, position in 1/4096 m, smallest-three rotation, velocities in 1/1024, sleeping | the same: varint units; rotation is a tag byte (0 identity, 1-4 left-out component) and three varints |
| Removed key | entity, body or value | the same, kind byte 1, 2, 3 |
| Module value | entity, id, version, data | same |

Lag compensation, pacing and tick time: "C++ lag compensation and tick pacing".

**Proof.** `retreat_engine_netcore_test`: `replication_test.cpp` (ports of `net_harness.rs`, under latency, jitter and
loss, converging to equal `state.hash`) and `net_state_test.cpp` (ports of `net_module_state.rs`,
`net_projectile.rs`, `net_pickups.rs`); `cpp_net_game` scenario `boxes` (port of the default Rust network scenario
plus a walker: server, native and browser client print the same bodies; pictures `cpp_net_boxes_native` in
`target/snapshots/cpp/`, `cpp_net_boxes_browser` in `target/snapshots/web_cpp_net/`). Not ported: the Rust
`preset_players`, `players` (module not ported) and the combat half of `walkers`.
Commands added: `net.bodies`, `net.states`, `net.remove`, `assert.net_corrections_at_most`.

## C++ network budget, interest and server-driven entities

Task N4, 2026-12-14: the Rust rules of "Send budget and quantization", "Private state", "Interest by area and
distance" and "Server-driven entities" above, on N3's replication. Where this differs from them, this wins. Opus
advisor reviewed the design.

**Where.** Contract: `net_interest.hpp` (`NetInterestZone`, `NetViewer`, `NetZoneWide`, `NetInterestRadius`,
`NetServerDriven`, `is_interesting`), `NetPrivateTo` in `net_state.hpp`. Netcore: `quantize.hpp`,
`interest_grid.hpp`, `state_delta.hpp` (budget, priority, held back), `replicated.hpp` (snapping, server-driven
apply). `ServerConfig::send_budget_bytes` (2400). `net.stats` adds `net-send ...` (server) and `net-receive ...`
(client).

**Same numbers as Rust, bit for bit:** `quantization.json` and `interest.json` are tests (`golden_test.cpp`, all
presets). The quaternion length is summed left to right and normalized by the reciprocal; that order is the one
that reproduces Rust's bits.

**Differences from Rust.**
- Snapping compares bits (Rust `==` left a -0.0 coordinate, which hashes differently from the +0.0 the wire carries).
- A state's removed keys and deferred tags are split over chunks too (Rust put all in the first).
- A client that despawns a server-driven entity outside a rewind remembers it and passes it to `restore_physics`
  (`removed_on_purpose`): otherwise every older snapshot refused the next correction.
- Bots (`takes_server_values`): "C++ bots and server send cost".

**Proof.** `retreat_engine_netcore_test`: `state_delta_test.cpp` (all ten `state_delta/tests.rs`),
`interest_test.cpp` (the seven `net_interest.rs` cases, two of them merged; `net_module_state.rs`
`private_state_reaches_only_its_client...`; 30 moving boxes converging to equal `state.hash` with a 200-byte budget,
latency, jitter and 5% loss; the `interest_grid.rs` property test against the per-entity rule). `cpp_net_game`
scenarios `join` and `boxes` pass native and browser. The reference `players`, `preset_players` and `walkers`
scenarios needed unported modules and combat (`walkers` runs since N5). The sandbox now allows
clients `physics.spawn_box` and `physics.push`, and replicates its counter and walker.

## C++ lag compensation and tick pacing

Task N5, 2026-12-14: the Rust "Tick pacing" and "Lag compensation" bullets above on N3/N4. Where this differs from
them, this wins. Opus advisor reviewed the design.

**Pacing** (`tick_pacing.hpp` holds every number and pure rule, as Rust; golden `tick_pacing.json`). The server
measures slack per input and sends `Timing` every 8 ticks; the client runs catch-up ticks when late and slows
`VirtualTime` when it has spare lead, or jumps its tick number beyond 256 ticks. `--connect` scripts without
`--real-time` ignore the clock speed. Commands `net.tick_time`, `assert.net_tick_time_below`,
`assert.net_input_wait_at_most`; `net.stats` prints `net-pacing`.

**Past poses.** `PoseHistory` (`retreat_engine_physics_app`, `pose_history.hpp`): the server records every tick,
`max_rewind_ticks` (64) deep; a client records received states (held-back entities marked, 256 deep). The near-only
rewind of Rust (anchors and steps) is kept and tested against a full rewind.

**Casts.** Contract `lag_compensation.hpp`: `cast_ray_at`, `cast_shape_at`, `cast_arc_at`, `view_tick_for_input`,
resource `LagCaster`; the physics library casts over a `PastScene` (past targets plus the fixed bodies they replace).
Past rotations are slerped with CoreSDK math. `assert.lag_ray_hit`.

**View of the past** (client): 6 ticks behind the newest state, advancing on live ticks by `1 / clock speed`, at most
32 ticks of drift before it snaps. The renderer asks for it each frame through `DrawnPast::fill`; a remote bodyless
`NetPose` entity that did not exist at that tick is `HiddenByPast`.

**Wire version 17** (the `Timing` message).

**Sandbox.** `walker_combat.cpp` and `walker_rocket.cpp` port the Rust demos (`cpp_combat.cmds`, `cpp_rocket.cmds`;
hashes new, as every physics hash).

**Proof and measurements.** `retreat_engine_netcore_test` (`tick_pacing`, `pacing`, `lag`, `frames`,
`motion` tests: ports of `net_pacing`, `net_lag`, `net_frames`, `net_motion`, `net_character` and the
slow-client cases of `net_slow_clients` / `net_harness`); `cpp_net_game` scenarios `join`, `boxes`, `walkers`, native
and browser (RX 7600, debug builds, 2026-12-14): server late inputs 0 / 26 / 0 (Rust reference: `boxes` 29,
`walkers` 0), no client late input or refusal; client corrections 1 to 5 (Rust 6 to 13).

**Scenarios waiting for modules:** `players` and `preset_players` need the `players`,
`orbit_camera` and `menu` modules (tasks MA1..MA4).

## C++ bots and server send cost

Task N7, 2026-12-16. Opus advisor reviewed the design and the diff.

**Bots** (`--bots <count> [--bot-first <n>]`, native): as Rust's `native_bots.rs` (same options, `{bot}`, summary
line, exit codes, first failure stops all). `retreat_engine_platform/src/bots.hpp`: one Host and one thread per bot,
no GPU, no loader thread; echoed log lines start `bot{n=<n>}: `. `ClientConfig::takes_server_values` (set for bots)
predicts nothing: no physics snapshot, no snapping, every value taken as the server sends it, and a retired entity the
server lists again is replaced. Proof: `bots_test.cpp`, `AClientThatTakesServerValues...`, and the `bots` scenario of
`cpp_net_game.mjs` (two processes of 16).

**Send cost.** A client is sent about 20 of the 530 module values it sees, and the C++ encoder paid for all 530 each
time: two name lookups and a copy of the name an entity, several allocations a value to measure and hash it. Rules now:
a value is encoded once per broadcast (`prepare_state`, one reused `ByteWriter`); `DeltaEncoder` keeps one map by
entity and walks it beside the name-sorted view (only an entity new to the client is searched); per client only listed
items are encoded. Guard: `StateDelta.ARestingViewIsNotEncodedOrSearchedAgain` (`SendStats::encodes`,
`name_searches`). Wire bytes, roster and order unchanged (version 17).

**Server tick, the Dungeon-Crawler server (game commit 1cba66a) with 32 client processes**, game and engine
**native-release** (clang-cl), 12-thread PC, mean of the steady 10 s window, two runs each, alternated (ms a tick):

| | inputs | simulation | send | tick | late inputs | ticks over 15.6 ms |
|---|---|---|---|---|---|---|
| before (engine 500c3ba) | 0.29 | 2.79 | 9.24 | 12.3 | 5700-7100 | about 47% |
| after | 0.21 | 2.90 | 4.33 | 7.44 | 670-690 | 1% |
| Rust, **dev** profile (measured by DC1) | 0.3 | 5.9-7.3 | 6-7 | 12-14.9 | | |

Per broadcast (every second tick), before -> after: read state 3.1 -> 1.75, prepare 2.6 -> 0.25, encode (32 clients)
7.4 -> 2.5, chunk 0.67 -> 0.15, transport send 1.8 -> 1.8. What is left is mostly reading 1640 values from the World,
the encoders and SCTP + DTLS + `sendto`, which libdatachannel does on the tick thread (Rust's transport had its own
threads). The Dungeon-Crawler load gate (`scripts/verify/load/run.mjs`: two `--bots 16` processes, 16 in the city, 16 in
the dungeon, server at High priority) passed twice on the same build: steady tick 7.1-7.5 ms, send 4.3 ms, simulation
2.8 ms, inputs 0.21 ms, 12 of about 2700 ticks over budget, no client correction, server 67-76 MB, 16 bots 313-424 MB.
The inputs figure is not a defect: 0.6-1.1 ms only in the first window (32 logins writing records), 0.2 after.

**Client bytes in `cpp_net_game` `boxes` (N7 follow-up, 2026-12-16).** The native client sent 47-48 KB alone and 66.9 KB
in the queue against a bound of 60 KB. Cause (measured, not guessed): the walker queues a command line every tick, each
input is repeated in every message until a state acknowledges it (`input_resend.hpp`, the same rule as Rust), so a
message holds about as many entries as ticks pass before the acknowledgement arrives. **Half of the bytes are repeats**
(26 KB of 48 KB alone), and one tick more of acknowledgement delay on a busy PC adds tens of percent. Not reproduced
here by CPU burners (45.9-47.7 KB). Decision: the repeats are the loss protection and stay; the assertion now measures
what the client had to say: `assert.net_bytes_below sent_new` (sent minus repeated entry bytes, `net-send-inputs
repeated_bytes=` in `net.stats`) below 40 KB (about 22 KB measured), and `sent` only as a runaway guard (150 KB).
`cpp_net_game.mjs --only <scenario>` runs one scenario.

**libdatachannel's runtime** (`peer.cpp`, `RuntimeUse`): starting (settings) and ending (`rtc::Cleanup`) happen under one
mutex with a user count, so a connection made while the last one cleans up waits for it. Before, a `weak_ptr` and a
destructor outside the lock let a new runtime start with peers while the old one cleaned up. Test
`Runtime.ANewUseWaitsForTheCleanupOfTheLastOne` (fails on the old order, checked). It cannot explain the 0xC0000005 seen
at `quit` in `spawner_input` and `third_person_camera`: those scripts run without `--server` or `--connect`, and only
WebRTC peers and servers call `acquire_runtime`.

## C++ UI

Task U1 (2026-12-13), after spike U (`engine/spikes/ui/`, throwaway; task U chose **RmlUi 6.2** with FreeType, SDL3 input on both targets). The Rust UI rules ("UI toolkit", "UI themes", "HUD readouts", "Debug UI" above) still hold: same command ids, usages, error texts and layouts.

**Where.** Contract, in `retreat_engine_api` (what modules use): `ui_panel.hpp` (`UiPanels`, `register_panel`, text field declarations, `compute_panel_layout`, stacking), `ui_hud.hpp` (`UiHud`, `register_hud_widget`, `compute_hud_layout`, stacks, badges, bars, maps), `ui_theme.hpp` (`UiTheme`, `UiArt`, `hud_panel_fill`, `item_tile_colors`, `tooltip_border`), `ui_color.hpp`. Layouts equal the Rust goldens exactly (`tests/ui_golden_test.cpp`). Engine: `retreat_engine_ui` (`view.hpp`: pure model to element tree and theme to stylesheet; `images.hpp`: pure pixel work; `src/runtime.cpp`: RmlUi; `src/render.cpp`: render interface; `src/commands.cpp`, `src/install.cpp`). No `#ifdef`; the platform layer installs it (`install_ui`), adds `draw_ui` to the frame and tells it the view size.

**Design (U2 keeps).**
- **The pure layout functions place everything; RmlUi only draws and hit-tests.** Each frame `build_view` makes the whole tree from what is shown and `reconcile` patches the document by key. A child that stays is never detached (RmlUi drops a half-done click on a detached element); a changed inline style removes its old properties first (setting the attribute only adds).
- **RmlUi exists only in an app that draws**, one per process (FatalError on a second). Without a device the commands act on the model alone, as the Rust `NothingDrawn` path. A failed theme (font or art) keeps the old look and fails the script naming the file.
- **Frame:** `ui.pointer` (PreUpdate, set `input.ui_gate`, writes `InputGate::pointer_over_ui`: over a button), `ui.run_presses` (Update: a command cannot run another), `ui.sync` (PostUpdate, before `render.draw_frame`), then `draw_ui` adds to the `ui` pass. So a snapshot shows what the same frame's command changed.
- **Colour:** RmlUi gives premultiplied sRGB; textures store `encode(linear(c)*a)` in `Rgba8UnormSrgb`, `ui.wgsl` linearizes vertex colors, blending is linear (as Bevy's, so `panel_min_alpha` holds). Gradients are Oklab strips; box shadows and the badge diamond are baked images (RmlUi has no `box-shadow` here: no layers or filters in the render interface, no clip mask).
- **Frame art covers the content box**, inside border and padding, as the Rust image nodes did.
- **Fonts and art** come through `AssetSource` (below); the built-in font is Fira Mono (`assets/font_license.txt`), embedded.
- **View size:** logical pixels (what pointer positions use), the renderer draws at physical pixels. The platform sets it: the window's size (native, on resize and display-scale events; web, the canvas, which the page's CSS fills the browser window with and SDL follows), or the render size headless (`render.resize`). The web draws at CSS pixels (no device pixel ratio), as before U1. `assert.ui_viewport <w> <h>` checks it.
- **Credits** for a shipped build: RmlUi (MIT), FreeType (FTL), stb (public domain), Fira Mono and the sandbox fonts (OFL).

**The sandbox is a library** (decided 2026-12-14, task MA1): `engine/retreat_engine_sandbox` holds everything the C++
Engine Sandbox adds (`install_sandbox(app, SandboxParts)`), and `engine/sandbox` is only its `main`. Another repository
builds its own sandbox executable with more modules in it: `add_executable`, then `retreat_engine_sandbox_app(target)`
(Retreat-Modules `retreat_modules_sandbox`, which turns `SandboxParts::demo_menu` off because the menu module takes its
place). The engine does not depend on Retreat-Modules (no `modules.pin` here). `cpp_net_game.mjs` takes `--app`,
`--web-dir` and `--scenarios <file.json>` for such an app, and `build_web.mjs --cpp` takes `--build-dir`.
`--modules a,b` (`?modules=a,b`, or a script's `# modules: a,b` line) is `LaunchOptions::modules`: such an app
installs those of its optional parts; the engine reads it nowhere itself.

**Sandbox** (`retreat_engine_sandbox/src/ui_demo.cpp`, `ui_demo_items.cpp`): the Rust toolbar, pause menu (`menu.toggle`, Escape), HUD demo widgets and `sandbox.ui_theme demo|art|default`, plus a debug panel `demo_test`. Buttons whose Rust commands need boxes or shaders run `sandbox.demo_press`.

**Checks.** Scripts `cpp_ui_{toolbar,menu,hud_boxes,hud_stack,theme,debug}.cmds` (gate `cpp_verify`, browser WebGPU and WebGL2) and `cpp_ui_resize.cmds` (gates `cpp_browser_resize:*`; `run_in_browser.mjs --resize-view-to`, which pins the viewport for `--web-dir` pages). Unit tests `retreat_engine_ui_test` replace `tests/engine/ui_commands.rs` (but `hide_all`, U2), the tests of `ui_theme.rs` and `ui_panels.rs`'s button-art test; `retreat_engine_api_test` `Ui*` replaces the unit tests of `ui_panel.rs`, `ui_hud.rs`, `ui_theme.rs`, `ui_art.rs`.

**Native real input (spike U's flaky check, decided U1): no native foreground check.** Windows gives a background window no typed text and may refuse to raise it, so it cannot gate. The gates are the command scripts, U3's SDL event-queue tests, a drawing test that clicks through `input.pointer_*`, and real DevTools input in the browser (same SDL translation).

**Numbers** (RX 7600, 1280x720, release, `render.benchmark 2000` headless): demo screen (toolbar, menu, HUD, art theme) 0.28 ms a frame against 0.19 ms with no UI (WARP 15.7 against 10.8 ms); the per-frame view diff (CPU, `ui.sync`) is not in that figure. Web: **+0.83 MB Brotli** (+2.7 MB raw wasm and js) over the same sandbox without the UI, embedded fonts and art included.
U2 (same PC and benchmark): no UI 0.18 ms, demo screen 0.20 ms, grid windows with tooltip and text field 0.25 ms.
The web code (js + wasm + html) is 1.40 MB Brotli, 0.12 MB less than before U2, because fonts and art are no longer
embedded (they are fetched from `assets/`).

**Grids, text fields and the rest (task U2, 2026-12-13).** Contract `ui_grid.hpp` (the whole of `ui_grid.rs`, goldens in
`tests/ui_grid_test.cpp`), engine `src/grid_view.cpp` (elements), `grids.cpp` (pointer, `ui.*` grid commands),
`text_fields.cpp`, `text_edit.cpp`, `extra_commands.cpp` (`ui.hide_all`, `input.pointer_move_to`), `files.cpp`.
- **The model owns text and focus** (`UiTextFields`). Natively our own pure editor edits it from U3's events; RmlUi only
  draws. While a field has the focus, every key pressed goes into `UiCapturedKeys` (no action sees it) and
  `InputGate::typing` is set. SDL text input runs natively only while a field is focused; Ctrl+V pastes.
- **Lost against Bevy's `TextInput`, on purpose:** no selection or clipboard copy, a click puts the caret at the end, no
  native IME composition. In the browser none of that applies: the page keeps one transparent `<input>` over each shown
  field (`window.__retreatText`, `web/index_cpp.html`; `use_page_text_fields`, `page_text_fields`,
  `apply_page_field_event` in `ui.hpp`), for phone keyboards and IME, and the game draws no caret.
- **Grids:** the pointer is read from the ordered input events (a fast click is not lost), keys from `just_pressed`
  (scripts add no events). Hover and target change only when the pointer moves. Drops are queued and run by
  `ui.grid_pointer`, never inside a command. Grid windows count as UI for the game's mouse.
- **Assets:** fonts, art and item icons come through the engine's `AssetSource` (`assets/` beside the executable;
  fetched in the browser), so a theme holds the script until its files are on screen and an icon appears when it has
  arrived (`assert.ui_images_loaded`). Paths are the Rust asset path rule.
- **Checks:** `cpp_ui_{item_grids,text_field,hide_all,theme}.cmds` (native, browser WebGPU and WebGL2), gates
  `cpp_browser_input:text_field:*` (typing through the page input) and, by hand in a window,
  `scripts/verify/windowed/cpp_text_field_pointer.cmds`.
- The art loading screen: "C++ renderer: instancing, prefabs and art streaming".

## C++ engine core

Task E1, 2026-12-11. Two libraries: `retreat_engine_api` (`engine/retreat_engine_api/`, namespace `retreat::engine_api`; the only engine target modules link) and `retreat_engine_core` (`engine/retreat_engine_core/`, `retreat::engine_core`; the frame loop, linked by apps and tests, not modules). Opus advisor reviewed the design; its changes are in.

**What a module sees (`retreat_engine_api`)**
- `App`: `add_system(Schedule, SystemDesc)`, `declare_set(Schedule, SetDesc)`, `insert_resource`, `install(plugin_id, install_fn, args...)` (explicit `install_<module>(App&)`; no static registration; a second install of one id is an error), `finish()`, `run_schedule`, `run_fixed_tick(TickKind)`. Registration mistakes (duplicate system or set id, unknown reference, cycle with its systems named, missing function, double install) are collected and returned together by `finish()` (`std::expected<void, AppError>`); registering after `finish()` and running before it are `FatalError`.
- Schedules, in frame order: `Startup` (once), `PreUpdate`, per fixed tick `FixedFirst`, `FixedUpdate`, `FixedLast`, then `Update`, `PostUpdate`, `Last`. A new schedule is one enum value plus `all_schedules` and `schedule_name`. `App::run_fixed_tick` is the one definition of a tick (net replays and catch-up call it too).
- A system is a plain function `void(*)(World&)`, **not** `std::function`: a capturing lambda would hide state outside the World, where snapshots and `state.hash` cannot see it (the Rust build's commands are plain `fn`s too); configuration lives in resources. Every system is exclusive (whole-world) and single-threaded; there is no parallel scheduler (determinism, single-threaded wasm). Ids are unique in the whole app, greppable, prefixed with the module (`physics.step`); systems and sets share one id space.
- Order (`compute_system_order`, pure, tested): a stable topological sort. `after`/`before` name systems or sets of the same schedule (a set means all members); sets are declared with `declare_set` by the module that owns the order contract (the Rust `*Systems` sets: `CommandScriptSystems`, `InputActionSystems`, `PhysicsControlSystems`) and can be ordered against each other. Among unordered systems **registration order decides**, so plugin install order is part of the contract.
- `World` = EnTT registry + names + resources. `Entity` is an opaque `uint32`; its bits depend on history (recycled indices, version): never put them on the wire, in hashes or saves, or use them to order anything. EnTT keeps 12 version bits and reuses the newest freed index first, so a slot churned every tick wraps in about 64 s and an old handle then looks alive: never keep an `Entity` as the identity of something long-lived; keep its name. A `Ts&` given to a `for_each_named_in_name_order` callback is invalid after the callback removes that component from, or despawns, any entity (EnTT moves the pool's last element): re-fetch with `try_get`. Sets are graph nodes (entry and exit), so an order through an empty set holds. Components: `add<T>` (add or replace), `get<T>` (FatalError naming entity and type when missing), `try_get<T>`, `has<T>`, `remove<T>`; `T` may be const for reads. Empty tag types: `add`/`has`/`remove` only. `Name` is owned by the World (`set_name`, `clear_name`, `name_of`, `find_by_name`, `ensure_name_is_free`, `spawn_named`, `namespaced_name(parent, child)` = `parent/child`).
- **Names are not forced unique** (advisor finding): the Rust build has legitimate transient duplicates (a retired body keeps its name for 512 ticks). So `find_by_name` fails with `Ambiguous` for two ("a lookup that finds two fails"), and commands that create a named entity call `ensure_name_is_free` (`spawn_named` does) as in `entity_names.rs`.
- **Iteration:** simulation code that changes state uses `for_each_named_in_name_order<Ts...>(fn(Entity, Ts&...))`: byte order of the name (`std::map<std::string>`, unsigned bytes, a test pins non-ASCII), unnamed entities skipped, the list is fixed first so `fn` may spawn and despawn (a dead entity or one that lost a component is skipped). A call costs about its matches, not the named entities (`World` keeps the name order until a name changes, and a sparse query sorts its matches' places; a test holds the limit): before 2026-12-16 every call listed every name, and the crawler's idle server spent 5.1 ms a tick on it (1.5 ms after). `for_each_unordered` is storage order: drawing, statistics and tests only.
- Resources (`world.resource<T>()`): one per type, heap holders (references stay valid), destroyed in reverse insertion order, `resource<const T>()` for read-only access, `try_resource`, `init_resource` (default if missing, so several plugins can ask for one), a missing one is a `FatalError` naming the type and how to fix it.
- Time (integer nanoseconds only, `time.hpp`; `App` inserts them): `FixedTime` (1/64 s = 15,625,000 ns; `tick()` counts ticks **started** including the running one, like Bevy's fixed clock; `elapsed_ns = tick * step`; `overstep_ns` for drawing; `set_tick` restores simulation time and never touches the overstep: "a rewind restores simulation time, never frame time"), `VirtualTime` (pause, speed 0..16, frame limit default 250 ms like Bevy, a client sets 1 s), `RealTime` (wall frame count and delta for timeouts and perf: never read in a system that changes simulation state), `TickContext { TickKind Live|CatchUp|Replay }` (screen-only clocks and the script runner run only on Live ticks). Modules read time as `resource<const FixedTime>()`; only the driver and rollback code mutate it.

**The frame loop (`retreat_engine_core`, `AppRunner`)**: `start()` = `finish()` + `Startup`; `update(real_delta_ns)`: virtual time advances (RealTime mode: clamped real delta times speed, 0 while paused; OneTickPerUpdate: one timestep, 0 while paused), `PreUpdate`, fixed ticks (RealTime: while the accumulator holds a step, overstep kept; OneTickPerUpdate, scripts: exactly one tick unless paused), `Update`, `PostUpdate`, `Last`. **Pausing `VirtualTime` costs no tick while frames keep running** (E2's pending work holds time with it). `run_catch_up_ticks(n)` runs `TickKind::CatchUp` ticks outside the accumulator (tick pacing). Not carried over: Bevy's first scripted update running no tick (the tick number at line N is now N; E2 must check any scripted tick count against `migration/reference/`).

**The engine API version** (task F1, 2026-12-15; `retreat_engine_api/engine_api_version.txt`): one line, today `0.1.1` (task R7 added `scene_look.hpp`); it started at `0.1.0`, the Rust `retreat_engine_api` package version the resolver plans of `migration/reference/modules.json` were made with (the Rust version came from Cargo; C++ has no package version, so this file is the source). CMake writes it into the generated header `retreat_engine_api/version.hpp` (`engine_api_version_text`, `version_test.cpp` pins the value) and fails the configure when the line is not `<major>.<minor>.<patch>`. It is what `module.json` `engine_api` requirements are checked against: `resolve(selection, manifests, Version::parse(engine_api_version_text))`. Retreat-Forge reads the *file* in the pinned engine checkout (it never builds the engine). Bump it when a module-visible engine change is breaking (first non-zero number) or additive (next number), and say so in the commit.

**`retreat_engine_game_app(<target> <assets folder>)`** (task F1; `retreat_engine_platform/CMakeLists.txt`): what every game executable calls after `add_executable`: links the platform layer, applies the compile options, copies the GPU runtime and the assets beside the executable and sets the web page's link flags. `retreat_engine_sandbox_app` is this plus the sandbox library; a generated game (Retreat-Forge) calls it without the sandbox.

**Decisions and trade-offs**
- **EnTT is in `world.hpp`** (deviation from plan section 3 "EnTT details never in headers"): component access is a template over user types and a pimpl would need a hand-written type-erased ECS. Kept: no EnTT type in a public signature, modules never include `<entt/...>`, one private `registry()` door so hooks, change tracking and snapshots have one place to land. **Every repository linking the api pins the same EnTT** (`entt` in its `vcpkg.json`, same baseline): two versions in one program would be an ODR violation.
- App, `World` and the ordering live in the api (a module's tests need only the api, and call `run_schedule`/`run_fixed_tick`); the frame loop is core.
- **Not built yet (needed by later tasks; add at the one door `registry()`):** `Added<T>`/`Changed<T>`/`on_remove` equivalents (Rust modules dress entities on `Added<T>`, cameras sync on `Changed<GameCamera>`; EnTT destroy signals fire in pool order, so hooks must not depend on each other's order or `despawn` must remove components in a defined order), snapshot/restore of `NetState` types (iterate registered types in `ID` string order, never the registry's pool order; restore = despawn what was spawned since, strip what was added since), `Name` unique-index for retired entities, `abort` instead of exceptions for `FatalError` if the simulation must never throw (it throws today at start-up and on programming errors only).
- Tests: `retreat_engine_api_test` (world, names, resources, ordering, app, time), `retreat_engine_core_test` (runner). Ported rules: `entity_names.rs` (find unique / fails on two / ensure free), `model.rs` `node_names_are_prefixed_with_the_model_name`, `command_script_runner.rs` `assert_entity_exists_rejects_duplicate_names`, `pending_work_holds_the_next_line_and_costs_no_tick`, `simulation_time_is_paused_while_work_is_pending`, and the "Even motion on screen" overstep rule.

## C++ commands

Task E2, 2026-12-11. The port of the Rust command layer and script runner, in the two E1 libraries. Opus advisor reviewed it; its findings are in.

**`retreat_engine_api` (what a module sees):** `CommandRegistry` (a resource; sorted ids), `register_command(App&, id, usage, handler)` (FatalError on a duplicate, empty or whitespace id, or after `finish()`), `run_command_line(World&, line)`, `CommandArgs` (`expect_count`, `parse<T>`, `rest`, `failure`), `CommandError`/`CommandErrorCode` and the four message factories, `find_unique_entity_by_name` / `ensure_name_is_free_for_command`, `SimulationRng`, `SimulationSeed::stream(stream, key)` (FNV-1a over seed LE, stream length LE, stream, key, into `RetreatRng::from_seed`). A handler is a plain function `CommandResult(*)(World&, const CommandArgs&)`, not `std::function` (state lives in resources, as for systems). `CommandOutcome::wait(n)` is how `wait` idles the script. **A command never runs another command**: nested `run_command_line` is a `FatalError` (a `running_` flag, cleared by a guard on exceptions); UI that a command triggers defers to the next system. Numbers are parsed by `parse_command_value<T>` with `std::from_chars` plus an own integer scan that reproduces Rust's `FromStr` reasons (overflow is reported before a later bad character; `+`/`-` edge cases; floats accept `inf`/`nan`, overflow gives inf). Error texts equal Rust's, including the unknown-command text that says `app.register_command(...)`; golden `migration/reference/values/command_errors.json` (56 parse cases, counts, lines, usage) and `derived_streams.json` are tests.

**`retreat_engine_core` (the runtime):**
- `install_engine_commands(app, seed)` (install id `engine.commands`; every app calls it first): `EngineLog`, `AppExitRequest`, `PendingCommandWork`, `SimulationSeed`, `SimulationRng`, the built-in commands (`wait`, `quit`, `assert.entity_exists`) and the **always-declared set `command_script.systems`** (physics and input order against it in every app, with or without a script). `assert.position` and `state.hash` come with transforms and physics (E3, P-tasks).
- `CommandScript` (`.cmds` text: `#` comments and blank lines cost no tick; `\r\n` accepted), `install_command_script(app, script)` adds the FixedUpdate runner (one line per tick, skips only `TickKind::Replay`: **catch-up ticks run lines**, as in Rust) and the `Last` hold system. `wait_until <max_ticks> <line>` and `repeat_until ...` are script constructs handled by the runner (`script_constructs.hpp`, pure `repeat_until_step`), texts and give-up timing as Rust. The first error logs `file:line: message`, stops the script (only the first error is kept) and requests exit code 1 (`script_end_exits_app`: native true, web false; `platform_traits.hpp`, which E3 made a CMake definition, no `#ifdef`).
- **Script timing (kept from Rust):** `AppRunner::set_first_update_runs_no_tick(true)` (what scripted apps use): the first update starts the clock and runs no tick; one tick per update after; line N runs on tick N (`FixedTime::tick() == N` inside it); `wait n` idles n ticks. Off by default, so E1's runner tests are unchanged.
- **Pending work** (`PendingCommandWork`: `begin`/`finish`/`fail`/`note_progress`, a progress counter): while busy, `hold_time_while_script_waits` (`Last`) pauses `VirtualTime`, so no tick runs and simulation time stands still; the next update after it ends resumes. Timeout 30 s **wall clock without progress**, counted from `RealTime::delta_ns` per frame, each gap at most 1 s (`max_counted_frame_gap_ns`), the first busy frame counts no gap. **A driver that runs a script must pass the real frame delta to `AppRunner::update`**, or a stuck snapshot never times out (E3's drivers: test it). The message names the frames and the longest gap (f32 text like Rust).
- `script_status_json(progress)` (pure; `loading`, `running` + line, `passed`, `failed` + failure, `none`; control characters including C1 escaped like Rust), `dispatch_command_line(world, source, line)` (runs, logs `source: message`, fails a running script; the one entry point for UI, keys and the bridge), `fail_running_script`.
- `LaunchOptions` (native `parse`/`from_main_args`, pure `from_url_query_pairs`, `play_token_of_fragment`, `headless_frame_wait`, `sound_muted`, `join_offered_server`): the Rust option set and messages, including the network, web serving, bots and `--lean-scene` flags (parsed, used by later tasks). Left out until their consumers: `ServerOffer::from_json` and `record_location`.
- `EngineLog` is a resource that keeps the newest 1024 lines (a long-running server must not grow) and echoes to stderr; `run_script_headless(app, max_updates)` is the loop the tests and a minimal headless app use.

**Tests are the spec.** Ported from Rust: command_registry, command_args and command_line tests, the `command_errors` and `derived_streams` goldens, `command_script.rs` (blank/comment lines, `assert_entity_exists_rejects_duplicate_names`, `pending_work_holds_the_next_line_and_costs_no_tick`, `simulation_time_is_paused_while_work_is_pending`, failure exits, `wait_until`, `repeat_until` and their pure step), `bridge_status.rs`, `launch_options.rs`, `entity_names.rs`. **Gap, stated on purpose:** `migration/reference/` logs hold no per-line tick numbers, so the tick test (`script_timing_test.cpp`, `scripts/ticks.cmds`) derives them from the Rust contract above, not from a recorded run. Differences kept: `CommandScript::read_file` error texts are ours (not the OS's), and invalid UTF-8 is not rejected.

## C++ navigation

Task P6, 2026-12-11. Library `retreat_engine_nav` (`engine/retreat_engine_nav/`, namespace `retreat::engine_nav`, header `"retreat_engine_nav/nav_grid.hpp"`): the port of `navigation.rs` ("Navigation grids" above). Contract-side: no engine internals, links only CoreSDK's math (a module links it alone), no unordered containers.

- **API.** `NavGridSettings`, `validate_nav_settings`, `NavGrid::from_boxes(settings, vector<NavBox>)`, `cell_of`, `center`, `is_walkable`, `is_walkable_at`, `line_is_clear`, `find_path`, `path_length`. Rust's panic on invalid settings is a `std::expected<NavGrid, NavError>` (message text identical: golden `settings_errors`).
- **Same answers as Rust, bit for bit.** A* over eight neighbours in the Rust neighbour order, integer costs 10/14, open list ordered by the total order (estimate, cell index) (`std::priority_queue` with `greater`), no corner cutting, then the same line-of-sight shortening. Float rules: `f32 as u32` is `saturating_to_u32`; `line_is_clear` samples with `from + (to - from) * t`; lengths use `sqrt` of a sum of squares (no FMA: `-ffp-contract=off`). The blocked-cell loop visits only the cells near each box (Rust visited every cell per box) with the exact Rust test, so results are equal and a mines-sized grid builds in under 1 ms.
- **Golden test:** `tests/nav_grid_test.cpp` reads `migration/reference/values/nav_grid.json` (13 grids, 520 paths, 7 settings errors; embedded in the wasm test) and compares columns, rows, every walkable row, every path point and length by float bits, `line_is_clear`, and error texts. Passes on all five presets. The five Rust unit tests are ported by name.
- `nav_boxes_from_world` (`nav_boxes.hpp`, task P5) reads the fixed cuboid `PhysicsBody` entities, so the library also links `retreat_engine_api`. **Vector types** are CoreSDK's (`retreat_coresdk_math` `Vec2`, `Vec3`, `UVec2`, re-exported in the namespace).
- **Benchmark** (`retreat_engine_nav_bench`, native only, not in CTest): 500 x 500 cells (250 m at 0.5 m), 1500 boxes: build 0.4 ms (native-release); 100 random queries, 18 reachable, 1.6 ms average and 25 ms worst (a search that exhausts an unreachable region). Monsters ask for paths rarely and per monster; a module that asks many times per tick should cache or cap its searches.
- Display of an f32 in messages (`display_float`) matches Rust's `{}` for the values the golden covers (`0`, `-1`, `-0.5`, `NaN`, `2000000`).
## C++ platform

Task E3, 2026-12-12. Three libraries and one app: `retreat_engine_gpu` (`engine/retreat_engine_gpu/`, `retreat::engine_gpu`: spike R's `GpuDevice`, WebGPU through Dawn natively and emdawnwebgpu in the browser, the WebGL2 backend with Tint's GLSL rewrite, WARP, PNG encoding; R1 extends it), `retreat_engine_platform` (`retreat::engine_platform`: `launch`, the snapshot command, the render host, the bridge), the sandbox app `engine/sandbox/` (`retreat_sandbox`, adds no game plugins; later tasks add the modules).

- **The only `#ifdef __EMSCRIPTEN__` files** are `platform/src/native.cpp` and `web.cpp` (plus the GPU backends' own internals, `webgpu_device.cpp`, which are the platform layer of the GPU code). `platform_traits.hpp` reads the CMake definition `RETREAT_PLATFORM_IS_WEB`. Both sides give `launch(argc, argv, title, add_game_plugins)` (the one entry point; `[[nodiscard]] int`, the exit code), `store_snapshot`, and the bridge functions (native stubs).
- **Install order** (`Host::create`, tested without a GPU): `install_engine_commands`, `LaunchOptions` resource, `install_render_host`, `install_command_script`, the game plugins, then the runner mode (`OneTickPerUpdate` when a script runs and not `--real-time`, else `RealTime`; `set_first_update_runs_no_tick` when there is a script) and `start()`.
- **Exit:** natively the process ends on `quit`, a failed line, or the window closing, not when a script merely passes (as Rust); exit code 0 ok, 1 failed, 2 bad arguments. A failed GPU, a missing script file or a network option (not in C++ until N1) says so and exits 2/1. On the web the page stays up and `__retreat.status()` says `passed`/`failed`.
- **Native window:** SDL3 (`SDL_MAIN_HANDLED`, no `SDL_main`), `--headless` makes no window and renders offscreen, `--software-renderer` picks WARP (as Rust). A headless frame renders only while a snapshot is pending.
- **`snapshot <name>`** (names: letters, digits, `_`, `-`, the Rust rule and message) is `PendingCommandWork`: the command queues a GPU read-back, `finish_snapshots` (`PreUpdate`) PNG-encodes it into `target/snapshots/cpp/<name>.png` (temp file then rename) and finishes the work, so the script holds, with no tick, until the file exists. **Folder decision:** `target/snapshots/cpp/`, relative to the working directory, beside Rust's `target/snapshots/` and `target/snapshots/web/`; the browser keeps pictures in page memory and `run_in_browser.mjs --snapshot-dir` writes them (`target/snapshots/web_cpp`, `..._webgl2`). An app started with `--no-render` has no GPU: `snapshot` fails saying so.
- **Render host:** draws through `retreat_engine_render` (see "C++ renderer core"); its picture depends on the tick, so it is deterministic.
- **Browser:** `web/index_cpp.html` defines `window.__retreat` (`command` Promise, `status`, `snapshot`, `snapshotPng`, `snapshotNames`) over a queue that `web.cpp` serves one request per frame through `run_command_line`; a command that asks to wait is an error there (refused while a launch script runs, as Rust). `?gpu=webgpu|webgl2|auto` (`LaunchOptions::gpu`, parsed in E2's URL parser) picks the backend; auto checks `navigator.gpu` first and falls back to WebGL2. The script is fetched in parallel with the device, status stays `loading` until the app runs, and a startup failure publishes `failed`. The JS bodies of `EM_JS` do nothing under node (the unit tests run there). **`EM_JS` bodies sit between `clang-format off/on`:** the formatter splits `!==` and `...` and breaks the page.
- **Build:** `node scripts/web/build_web.mjs --cpp web-dev|web-release [--no-build] [--out target/web_cpp]` (`build_web_cpp.mjs`) builds the preset through `cpp.mjs`, then writes `<app>.js`, `<app>.wasm`, `index.html`, `retreat-server.json` and `scripts/verify/`. Run: `node scripts/web/run_in_browser.mjs scripts/verify/cpp_snapshot.cmds --web-dir target/web_cpp --snapshot-dir target/snapshots/web_cpp [--query gpu=webgl2]`. Without a GPU the runner's SwiftShader start gives WebGL2 only (the page falls back by itself).
- **Compressed web files** (task A2, 2026-12-16). `build_web.mjs --cpp web-release` writes `<file>.br` and `<file>.gz` beside every file that compresses to 90 % or less (`scripts/web/compress_web.mjs`, shared with the Rust release build); `web-dev` writes none. The game server (`retreat_engine_net/web_files.hpp`, used with `--serve-web`) sends the best copy the browser accepts, with `Content-Encoding`, the original type, `Vary: Accept-Encoding`, `no-store` and `nosniff`, and compresses nothing itself; the website does the same for `/builds/`. **Both copies, because Chrome accepts Brotli only over HTTPS or from localhost:** a LAN player on plain HTTP gets gzip.
- **Debug builds are `/Od` again** (task T2, 2026-12-13). E3 had forced `/O1`: at `/Od` each clang-cl object carried its own `std::string` `compare`, the linker picked it over the copy inside the cl.exe-built Dawn, and Dawn crashed in shader-module creation. The dependencies are now built with clang-cl ("C++ toolchain").
- **Limits:** no audio yet (later tasks); SwiftShader WebGPU needs separate flags and is not used (WebGL2 fallback instead); `Host` is made with `new` behind a NOLINT; the GPU library keeps folder-level `.clang-tidy` overrides. A snapshot that times out is abandoned, so the page keeps answering (R1).
- **Evidence (2026-12-12, RX 7600, Windows):** native headless on the GPU and `--software-renderer` (WARP), browser WebGPU and WebGL2 all write the four `cpp_snapshot_*` pictures; the browser pictures equal the native ones to the eye. A failing script exits 1 natively (`cpp_fail_probe.cmds:2: ...`) and shows `failed` in the page.

## C++ saves and records

Task E4, 2026-12-11. Library `retreat_engine_store` (`engine/retreat_engine_store/`, namespace `retreat::engine_store`; no World, links only nlohmann_json) holds the contracts and backends; the `save.*` / `records.*` commands and the installation are in `retreat_engine_core` (`store_install.hpp`). Port of `save_store.rs`, `record_store.rs`, `storage.rs`, `records.rs`, `platform/native_records.rs` and the save backends; error texts, usages and file layout are the Rust ones.

**JSON formatting rule (every module's own documents follow it).** Stored text must be byte-identical to serde_json 1.0.154's (`Value`, no `float_roundtrip`, floats by zmij): objects with keys sorted by byte, compact, no trailing newline, `\u00xx` lowercase for control characters, non-ASCII and 0x7f raw. So: build documents as `retreat::engine_store::Json` (`nlohmann::json`, its default **sorted** map), serialize only with `write_json_text` and read only with `parse_json_text` (own parser, serde's error texts and positions, recursion limit 128). **Never call `Json::dump`, `Json::parse` or `operator==` on a document** (different float text, different errors, `5 == 5.0`); compare with `json_equal` (serde's rule: `5` is not `5.0`, `-0.0 == 0.0`). This is the one exception to the root rule "`nlohmann::ordered_json` in the Rust struct's order": saved and record documents are serde `Value`s, so their order is sorted, not struct order; a module that wants a struct on disk converts through a `Json` object. Numbers keep their class: integers (u64, i64) stay whole, a float prints as zmij prints it (`1.0`, `0.1`, `1e-7`, `1e+21`; plain notation for decimal exponents -5..=15), `-0` is the float `-0.0`, a non-finite float is `null`; `format_json_f64` is the one float formatter. Intended difference: C++ reads decimals with `std::from_chars` (correctly rounded); serde without `float_roundtrip` is one ULP off for about one serde-written text in five (significand and power of ten in f64; measured), so Rust re-reading a record may hold a neighbouring double where C++ holds the exact one. Bytes written back are identical either way. Parser exceptions (`ParseFailure`) never leave `json_parse.cpp`; the one `std::free` of a string JavaScript allocated (`platform_save_web.cpp`) is not unit-tested (the web localStorage path cannot run under node) and is reviewed instead. Proven by goldens made with serde_json itself (`tests/data/rust_goldens`: about 8000 float bit patterns and 70 parse cases) and by writing back every record and save of both `migration/reference/` folders.

**Files.** A save is `saves/<module>.json`, a record `records/<owner segments>/<part>.json`, a commit journal `journal.json`, the lock `.lock`; written through `<name>.json.tmp` then rename (no fsync, as Rust), read as bytes with a UTF-8 check (no BOM stripping, no CRLF translation). The lock is Rust's (Windows `LockFileEx` over the whole file with shared read/write/delete access; POSIX `flock`), so a Rust and a C++ server can share a folder and either finishes the other's journal. Native or wasm is chosen by CMake, not `#ifdef`: `platform_save.hpp` (`make_platform_save_backend()`, native files in `saves/`, web `localStorage` key `retreat.save.<module>` through `EM_JS`; the web path is not exercised by the node tests) and `folder_lock_*.cpp`. Under wasm the record backend is memory (no second process).

**Wiring (`Host::create`).** `install_engine_saves` and `install_engine_records(app, record_location(options, has_file_system))` run after `install_command_script` (a script means memory saves and records) and before the game plugins. A network client install (not built yet) calls `remove_record_store(world)`; `World::remove_resource<T>()` and `Resources::remove<T>()` were added to the api for it.

**Tests (ported from Rust):** `save_store.rs` (all nine), `record_store.rs` (all five), `native_records.rs` (restart and deleted owner, crash journal, two servers on one folder as two threads, stale write across two backends, damaged journal), `native.rs` (file saves), plus the goldens `save_documents`, `save_errors`, `record_documents`, `record_errors`, `record_journal`, the engine and Dungeon-Crawler reference files (copied into `retreat_engine_store/tests/data/dungeon_crawler`, `.gitattributes` keeps their bytes) and the commands (`store_commands_test.cpp`).

## C++ input

Task U3, 2026-12-12. Opus advisor reviewed the design.

**Where.** Contract, in `retreat_engine_api`: `input_key.hpp` (`InputKey`; `input_key_names` is the one name table), `input_actions.hpp` (`InputAction`, `register_action`, `InputActions`, `KeyCapture`, `{key:<action>}` labels, the set `input.actions`), `analog_input.hpp` (`AnalogInput`, `register_axis`, `CursorCapture`). Engine: `retreat_engine_input` (no platform code: events, `InputState`, the frame systems, the cursor rule, the `input.*` commands and asserts; `input.hpp` draws the frame order). Devices: `retreat_engine_platform/src/sdl_input.cpp`, SDL3 on both targets.

**Rules.**
- **A tapped key is down for one tick, not one frame** (task A2, 2026-12-16): released after the first tick that saw it (`FixedLast`), or by the frame while the clock is paused. Rust releases it after the frame, so a slow frame with many catch-up ticks held it in all of them (one click fired two or three shots). A real press still lasts whole frames, so games are played from release builds.
- **`RETREAT_PLATFORM_URL` is https, or http only for this computer** (security review, 2026-12-16): the link carries the server key and the relayed DTLS fingerprint that protects players' play tokens.
- Two ways in, as in Rust: `input.key_down|key_up|tap` change key state at once (held in the same tick); device events and `input.pointer_*|type_keys|press_key` are queued and applied at the start of the next frame.
- `just_pressed` is cleared in `Last`, so a bridge command served before the frame is not lost. A repeat or a second press of a key that is down presses nothing. Losing the focus releases every key and mouse button (Rust kept mouse buttons); in the browser the canvas's `blur` counts. Scripted pointer moves are never mouse look.
- Errors of `bind`, `unbind`, `set_keys`, `force_axis` and `parse_input_key` are message strings (they only become command errors). `float_text.hpp` repeats nav's f32 formatting because nav links nothing.
- `InputGate { typing, pointer_over_ui, hold_all }` is the ONE place where the UI (U1/U2) and art streaming take input from the game: write it from a `PreUpdate` system in the set `input.ui_gate`. A mouse press over the UI is never held, also in the frame of the press (the Rust build held it for that frame's ticks).
- Keys are physical positions (SDL scancodes).
- A mistake that Rust panicked on at `finish` (an action with an unregistered command, an axis over an unregistered action) is a `FatalError` from the `input.check_actions` Startup system.
- Cursor: SDL relative mouse mode on both targets; in the browser `PointerFacts::locked` comes from `document.pointerLockElement`, and a click asks for the lock again. The page lets only one lock request be in flight (`web.cpp` wraps the canvas's `requestPointerLock`): SDL asks on a click while the cursor rule asks again, and Chrome rejected the second request and then never granted the lock (about 1 run in 36 of `cpp_browser_input:pointer_lock`).
- The page's SDL window takes `#retreat-canvas` (keys only while the canvas has the focus) and creates no GL or WebGPU context, so the device and the WebGL2 fallback still claim the canvas.

**Real input.** Natively `tests/sdl_input_test.cpp` puts events into SDL's queue (`SDL_PushEvent`), which needs no window or foreground; window messages (the spike's `PostMessageW`) were unreliable. End to end is the browser, with trusted DevTools input: gates `cpp_browser_input:devices:webgpu|webgl2` (`run_in_browser.mjs --real-input`) and `cpp_browser_input:pointer_lock:webgpu` (`--click-for-pointer-lock`). Native pointer lock in a window has no automated check.

**Left for later tasks.** Key capture UI and saving bindings (`keys` / `set_keys`) come with the keybindings module; no gamepad.

## C++ audio

Task U4, 2026-12-12. Library `retreat_engine_audio` (`engine/retreat_engine_audio/`, `retreat::engine_audio`) over **miniaudio** (vcpkg port, header only, Unlicense / MIT-0; native devices, Web Audio in the browser), the contract headers in `retreat_engine_api` and the asset and once-queue pieces in `retreat_engine_core`. Ports `audio.rs`, `sound_events.rs`, `once_queue.rs` and the two contract files; behaviour as the "Audio" and "Sound events and positions" bullets above except where listed here. Two Opus advisor reviews.

**Contract (`retreat_engine_api`):** `sound.hpp` (`SoundPlayback`, `SoundPosition`, `SoundListener`, `spatial_mix`, `SoundEvent`, `SoundEvents`, `add_sound_contract`), `effect_time.hpp` (`EffectTime`, `effect_memory_ticks` 1024), `net_view.hpp` (`NetViewTick`, `NetSimulatedTick`: **the net tasks write them**; `NetSimulatedTick` is the client's server tick number, not `FixedTime::tick`), `number_text.hpp` (floats as Rust prints them). A module calls `add_sound_contract` and `play` without the audio engine.

**Core pieces other tasks reuse:** `OnceQueue<T>` (once per id through replays; visual effects, R6), `resolve_asset_location` (the Rust `asset_paths.rs` rule), and `AssetSource` / `Assets` (bytes of an asset, maybe on a later frame; the platform provides files natively and `window.fetch` of `assets/<path>` in the browser; R2 loads through it). Natively the assets folder is `assets/` beside the executable (the sandbox build copies `sandbox/assets` there) or `$RETREAT_ASSET_ROOT/assets`; `build_web.mjs --cpp` copies `--assets <dir>` (default `sandbox/assets`).

**Engine** (`install_audio(app, muted)`, installed by `launch`):
- What is "playing" is the entity and the fixed clock, never the device (length rule: rodio's, frames to truncated nanoseconds).
- **Muted** (a script or `--headless` without `--sound` / `?sound=1`, and `--no-render`) opens **no device** (Rust opened one at volume 0): no sound card needed, no browser `AudioContext`, and everything else runs. A device that cannot be opened logs a warning and stays silent.
- Our code starts no thread; natively miniaudio runs its own device thread (as SDL and Dawn run theirs), which touches only what `AudioOutput` owns. No resource manager (it wants a thread), no AudioWorklets; on the web it mixes on the main thread with a 2048-frame period.
- **Browser gesture:** miniaudio unlocks on click and touch; `web/index_cpp.html` also resumes every `AudioContext` on the first key press and exposes `__retreat.audioState()`. `run_in_browser.mjs` samples it 300 ms after its key press, which is now and then too early for a device that is still opening.
- Positional sounds are averaged to mono and panned to the Rust build's speaker levels (0.75 both ahead, 1.0 / 0.5 to one side; `speaker_gains`). No pitch, fades or buses.
- **WAV only** (the Rust build also took `.ogg`; every asset of every game is 16-bit WAV). Add `stb_vorbis` with the first `.ogg` asset.
- Order: `audio.end_finished_sounds` (FixedUpdate, before the script line), `audio.take_sound_requests` (FixedLast, set `sound.take_requests`: the net task counts its tick after it), then in `Update` start, measure, mix.
- **Sound entities are local to a machine:** rollback must neither restore nor despawn them, and they are never replicated (N and P5).
- A load failure fails the script naming the sound and path; a failed file is retried on the next request.

**Commands:** the Rust ids (`audio.play|music|stop|stop_all|volume|status|event`, `assert.audio_playing|audio_not_playing|audio_volume|audio_events|audio_played|audio_mix`) plus `assert.audio_output <device|silent>`.

**Proof:** `tests/` (ports: the five contract tests of `sound_playback.rs` / `sound_events.rs`, the two of `once_queue.rs`, the four of `asset_paths.rs`, the three `sound_has_ended` tests of `audio.rs`, the side-loudness test of the engine `sound_events.rs`; plus mixed frames read back without a device, a replayed tick playing nothing, script holds, golden texts). `scripts/verify/cpp_audio.cmds` and `cpp_sound_events.cmds` are in `CPP_VERIFY_SCRIPTS` (native and browser); `cpp_audio_sound.cmds` needs a real device (`--sound`, browser `--query sound=1`), run by hand. Web-release cost: wasm +306 KB (561 to 867 KB; Brotli 204 to 299 KB), JS +56 KB (Brotli 20 to 33 KB), plus the assets copied.

## C++ website link

Task N6, 2026-12-13. Library `retreat_engine_site` (`engine/retreat_engine_site/`, `retreat::engine_site`, native only);
contract `retreat_engine_api/platform_link.hpp`; commands `platform.status`, `assert.platform_replies`
(`retreat_engine_core/platform_install.hpp`). A server started with `RETREAT_PLATFORM_URL` and `RETREAT_PLATFORM_KEY`
is linked; every other app keeps `NoPlatform`. Opus advisor reviewed the design.

- **Platform calls and identity** (libcurl): the Rust adapter's endpoints, texts and retry rule. Calls and token
  verifies run on two worker threads, never a tick; the check answers Pending while a verify is out, at most 32 at
  once. A play token is single use and a reconnect sends the same one: an accepted token is accepted again only from a
  hello whose `resume_of` is a connection it was accepted on and whose random `nonce` is that client's.
- **Connection setup.** Game data flows directly browser to server over WebRTC. The server keeps one outbound
  WebSocket to the website (`relay.hpp`, messages in `relay_messages.hpp`; no inbound TCP, no certificate, so it binds
  signaling to 127.0.0.1 unless `--serve-web`), reconnects with 1 to 10 s backoff and keeps its server id (a per-run
  nonce). The page posts its offer to `/api/v1/relay/<id>/rtc`. The website side is Retreat-Website `CLAUDE.md`,
  "game server relay".
- **Offer file.** `retreat-server.json` is `{"server_id": "<32 hex>"}` (the website answers it from its registry;
  `--server-offer-file` also writes it) or `{"server_id": null}`: the page's own origin is the game server
  (`--serve-web`). The page reads it unless the URL has `?connect=`.
- **LAN** (`--serve-web`): page and `POST /rtc` over plain HTTP from the game server (not a secure context: WebGL2),
  LAN address detected from the default route (`--lan-address` overrides).
- **A website outage stops only new joins and rejoins**; running matches never touch it. A player whose link drops
  during an outage cannot rejoin until it ends (setup goes through the website).
- `--serve-web` on a linked server is refused: LAN pages carry no play token.
- **Proof:** `retreat_engine_site_test` and the gate `cpp_platform` (`scripts/verify/cpp_platform.mjs`: real website
  at the commit pinned in `cpp_platform/website.mjs`, browser join, outage, rejoin, reused token).
  `net.drop_link` cuts a client's connection as a network drop would.
- **Measured** (2026-12-13, one PC): 6.2 s from pressing Play to joined (page load included); 0.8 s from a cut
  connection to rejoined.
- **Not done:** players behind NATs that block direct UDP (no STUN/TURN, no announced public address); several website
  instances; Firefox, Safari and a second device untested.

## C++ parity with the Rust sandbox

Task S, 2026-12-14: phase 3 is closed. The inventory (every Rust check and its C++ version), the picture, hash and
tick-timing verdicts and **what module and game tasks must still run** are in `migration/parity.md`. A sandbox demo a
script needs lives in its own file (`engine/retreat_engine_sandbox/src/boxes.cpp`, `pickup.cpp`). `format` runs clang-format in
batches: the engine's file list passed Windows' command line limit (CoreSDK `cpp/tools/batches.mjs`).

## Architecture rules

- Dependency direction: `Retreat-CoreSDK` → `retreat_engine_api` (contract) → engine libraries and modules → generated game. Never reverse it.
- **Shared generic helpers:** check `Retreat-CoreSDK` first. A helper stays in the engine until a second consumer (a module) needs it; then move it to CoreSDK instead of copying it (what belongs there: `../Retreat-CoreSDK/CLAUDE.md`). Shared gameplay concepts go in `retreat_engine_api`, not in CoreSDK.
- Modules depend on `retreat_engine_api` (types, components, functions), never on each other and never on engine internals.
- Expose a small, stable, documented contract; bump `engine_api_version.txt` for module-visible changes ("C++ engine core"). Keep renderer, physics and networking internals private.
- Platform-specific code lives only in the platform layer ("C++ platform"); single-threaded wasm is the baseline (root `../CLAUDE.md`, "Threads").
- Configuration must be reproducible: the same module selection must rebuild the same project.
- Generated project structures must be predictable and documented so humans and AI agents can customize them safely.
- Distinguish trusted first-party modules from untrusted third-party or AI-generated code. C++ gives no sandboxing.

## Working rules

- Keep the initial implementation as simple as reasonably possible.
- Do not modify sibling repositories from this one without being asked.
- Write documentation and code comments in English.

## Verification

How a change is proven: "C++ verification" (unit tests are the only checks; scripts, snapshots, browser and network runs are tools). Order of preference: a unit test of a pure rule; a command script run headless natively; the browser only for what native cannot show; the in-process network harness before real processes. Determinism: the same script gives the same `state.hash` on every preset that can run it.

**Performance commands** (all exist): `perf.frame_time` logs the average and maximum wall-clock frame time of the last 60 frames; `assert.frame_time_below <ms>` asserts the average (needs 10 frames; tolerant by design: it uses the wall clock, because under a script every engine clock advances one fixed tick per update; measure after warm-up and give CI's software renderer headroom). `perf.counts` logs entities, meshes and visible meshes; `perf.assets` the prefab, model, mesh, material and image assets held; `assert.entities_below <n>` and `assert.visible_meshes_below <n>` are exact. `render.benchmark <frames>` measures drawing ("C++ renderer core"). Network: `net.stats`, `net.tick_time` and the `assert.net_*` bounds ("Network commands" above).

## Rules without a fast test (task Q4a, 2026-12-17)

Every C++ test runs in at most 0.1 s in `native-debug` (the user's rule; root `CLAUDE.md`, "Working rules"). The rules below
lost their automated test because no 0.1 s version exists; try them by hand, or restore a test with a smaller scene.
Real defects found on the way: the mip chain of every texture and the byte-by-byte file reads (`folder_reader`, the store's
`read_text_file`) cost 60% and 70% of a model load in a debug build (fixed in `image.cpp`, `asset_server.cpp`, `file_io.cpp`).

- **A read-back given up on leaves no callback behind** and **reports exactly once past its time limit** (gpu tests
  `a_read_back_given_up_on_leaves_no_callback_behind`, `..._reports_exactly_once_even_past_its_time_limit`): each needs a
  device of its own (0.26 s).
- **WebRTC transport:** heartbeats keep a quiet connection alive, a client that stops polling times out, joins beyond
  the pending limit wait their turn, a refused or unreachable port (Windows takes 1-2 s per attempt). The pure rule is
  `liveness_test`; the 503 and 500 answers of the signaling are tested with a fake server.
- **A real shader compile failure** (Dawn's own message and the `shaders/<file>:<line>:` mapping of it) is tested nowhere
  now: the host tests use a fake device that makes up its error text. `scripts/verify` shader scripts (a tool) show it.
- **A real-device PNG through `Host`** (the old snapshot test): the fake gives an 8 x 8 picture; real read-back is the gpu
  tests'.
- **A refused connection in `send_http`** (an OS refusal takes 1-2 s on Windows): a 503 from a fake site is tested.
- **Box-on-box contact in `Settling`:** 40 boxes in one layer only touch the floor (the old 200 stacked); stacking is
  `Stacking.*`, which has a 5 box pyramid.
- **Host-level shader tests run on a fake device** (`retreat_engine_platform/tests/fake_device.hpp`); compiling and drawing
  with a real device is the render and gpu tests' (a shared WARP device in a gtest environment).
- **Network timing at seconds scale** (`latency_test.cpp`, deleted): another player sees an action within
  `local_latency_budget_ms` after joining and a minute later, after a stalled join, after either window froze for 1 s
  and 3 s, after a late join; and the other player moves evenly while the observer drains its lead. They need 6 to 70
  seconds of 75 fps play. The pure pacing rules are `tick_pacing_test`; nothing tests the delay end to end now (the
  walkers scenario of `cpp_net_game`, a tool, shows only that the games run).
- **Pacing:** a client whose clock runs 5% fast never piles up lead (needs about 2000 ticks); a slow renderer's late
  inputs fall below 64 per 640 ticks once its pacing has converged (about 600 ticks); a stall longer than 2 s and frame rates
  of 60 and 144 per second in `Frames` are not tried.
- **Chunking on a real size limit:** the loopback network has no message size limit, so no integration test fails when
  the chunk size is removed (checked by mutation); the cutting is tested by `state_delta_test` only.
- **Send budget:** many moving bodies converge under a 200 byte budget with latency, jitter and 5% loss (30 boxes, 900
  ticks; `SendBudget.ManyMovingBodies...` deleted, an 8 box version did not converge in 0.1 s). The budget's own rules are
  `state_delta_test`.
- **Removed entities are purged after the rollback window** (512 ticks) in `NetState` (the last assertion of
  `RemovedEntitiesAreRetiredAndPurged`, removed: it needs 600 ticks); retirement is still tested, the purge itself is not.
- **Long rollback window:** a restore after 512 ticks (`Rollback.ALongWindowStillMatches` now 128 ticks).
- **The crash dump** of an unhandled crash (`crash_dump_test.cpp`, deleted: it starts a child process, 0.1-0.25 s; the
  file is in git history, commit before Q4a).
- Reduced, not removed (also: `Pacing.AClockThatDriftsSlowIsCaughtUp` now allows 13 late inputs in 64 ticks instead of 64
  in 640 (20% against 10%); `SlowClients.*` run with burst limits scaled by 1/8 and `ServerLimitDefaults` pins the
  production ones; `SlowClients...GetsARequestThroughAtOnce` has 2 slow frames of 30 ticks, so its backlog may fit one
  message; `PoseHistory` 12 worlds instead of 40; `Rollback.ManyBoxes` 24 boxes instead of 96; the record thread test
  5 adds per server instead of 40; `ReferenceFilesTest` writes one file per kind through the disk store): scenes and tick counts of the replication, prediction, motion, slow-client, interest and
  reconnect tests (`Reconnect` takes `HarnessConfig::reconnect_window_ticks`), the rain scene of the physics
  determinism goldens (24 boxes, 300 ticks; `state_hash 0x1e4ff1fc6b57d506`, re-recorded 2026-12-17).
- **Seams added** (defaults unchanged): `RelayConfig::backoff_scale` and `poll_interval`,
  `WebRtcClientConfig::retry_wait_ms`, `HarnessConfig::reconnect_window_ticks`, `mover_harness(..., clients)`.
- **Trimmed again 2026-12-20** (best of three, quiet enough PC): `Replication.DeltasConvergeWithLossAMovingBodyAndARemoval`
  uses 3 boxes (convergence needs about 140 ticks; 135 fails), `Motion.LagJitterAndLossAreCorrectedAndConverge`
  settles 12 ticks instead of 25, `Determinism.TheOrderBodiesWereAddedInDoesNotMatter` runs 45 steps instead of 90,
  `NetState.ABroadcastOfMoreThan64MessagesArrives` sends 70 messages instead of 100 (the rule is "more than 64").
