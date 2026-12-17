#!/usr/bin/env node
// Every gate of the engine: a run starts only the automated tests (`TEST_GATES` in scripts/checks/lane_plan.mjs, the
// user's rule of 2026-12-17); the others run only when named (`--only`, `--fast --verify`). THE gate list of this repository (the one place;
// CLAUDE.md points here instead of repeating it). The runner and its options: scripts/checks/run_checks.mjs.
//
//   node scripts/verify/all.mjs                 the automated tests, once, when a task is finished
//   node scripts/verify/all.mjs --fast [--verify outfit] [-- -p retreat_engine art_zones]   while working
//   node scripts/verify/all.mjs --list          the plan
//
// Lanes: `cargo` gates share Cargo's lock on a target folder, named in `uses` (target/debug,
// target/wasm32-unknown-unknown/debug, target/wasm32-unknown-unknown/web-dev); `native` verify
// scripts run the built sandbox directly (no `cargo run` each); `browser` checks need the web build;
// `cpp` gates (C++ builds and tests, `scripts/checks/cpp_gates.mjs`) run one at a time;
// `timing` gates (the network scenarios) run last, one at a time; other lanes run below them in CPU priority (gate_priority.mjs).

import { resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { cppGates } from "../checks/cpp_gates.mjs";
import { runChecks } from "../checks/run_checks.mjs";
import { CPP_SIMULATION_FOLDERS, CPP_VERIFY_SCRIPTS } from "./cpp_lists.mjs";

const ROOT = resolve(fileURLToPath(import.meta.url), "..", "..", "..");
const SANDBOX = resolve(ROOT, "target", "debug", process.platform === "win32" ? "retreat_sandbox.exe" : "retreat_sandbox");
/** The sandbox run directly finds its assets through this (what `cargo run` gives it via CARGO_MANIFEST_DIR). */
const SANDBOX_ENV = { BEVY_ASSET_ROOT: resolve(ROOT, "sandbox") };
const RUNNER = "scripts/web/run_in_browser.mjs";
/** The C++ sandbox (native-debug build) that runs the C++ verify scripts; the Rust scripts never use it. */
const CPP_SANDBOX = resolve(ROOT, "engine", "build", "native-debug", "sandbox", process.platform === "win32" ? "retreat_sandbox.exe" : "retreat_sandbox");
/** The page the browser runs them in: web/index_cpp.html and the web-dev build (`build_web.mjs --cpp`), served from here. */
const CPP_WEB_DIR = "target/web_cpp";
/** A C++ script in the browser, on one backend: `webgpu` is the page default, `webgl2` is `?gpu=webgl2`. */
function cppBrowserCheck(stem, backend) {
  const query = ["--query", `gpu=${backend}`];
  const pictures = backend === "webgl2" ? "target/snapshots/web_cpp_webgl2" : "target/snapshots/web_cpp";
  return {
    name: `cpp_browser:${stem}:${backend}`,
    pool: "browser",
    needs: ["cpp_web_page"],
    run: ["node", RUNNER, `scripts/verify/${stem}.cmds`, "--web-dir", CPP_WEB_DIR, "--snapshot-dir", pictures, "--timeout", "600", ...query],
  };
}

/** A C++ page check that needs trusted input from the runner (`option`), with its script in scripts/verify/browser/. */
function cppPageInputCheck(name, script, option, backend, ...values) {
  return {
    name: `cpp_browser_input:${name}:${backend}`,
    pool: "browser",
    needs: ["cpp_web_page"],
    run: ["node", RUNNER, `scripts/verify/browser/${script}.cmds`, "--web-dir", CPP_WEB_DIR, "--snapshot-dir", `target/snapshots/web_cpp_${name}`, "--timeout", "600", "--query", `gpu=${backend}`, option, ...values],
  };
}

/** A browser check: the runner on one script of the web build. */
function browserCheck(name, script, options = []) {
  return { name: `browser:${name}`, pool: "browser", needs: ["web_build"], run: ["node", RUNNER, script, "--timeout", "1800", ...options] };
}

// What each timing gate proves, as paths (the one place; the user's rule of 2026-12-08: a timing
// check runs only when the change can affect what it proves; `scripts/checks/timing_selection.mjs`).
// The network scenarios prove networking, physics and the simulation between real processes, so they
// watch the whole engine and contract crates except the files listed as drawing, UI, saving or
// tooling only (a new engine file runs them until it is listed here), the sandbox code they play,
// their own scripts, and versions. Browser variants also watch the page and its scripts.

/** Engine and contract files that cannot change what a network scenario proves. */
const NET_NEVER = [
  ...[
    "animation", "audio", "camera", "character_outfit", "crystal_visual", "disc_visual", "ground_rect_visual",
    "gpu_pipeline_errors", "headless", "hit_flash", "material", "material_glow", "mipmapped_image", "model",
    "motion_record", "navigation_commands", "perf", "prefab", "records", "shader_material", "snapshot", "storage",
    "ui_grids", "ui_hide_all", "ui_hud_boxes", "ui_theme", "platform/native_bots", "platform/native_records",
    "platform/wasm_tests", "platform/wasm_text_fields", "net/harness",
  ].map((file) => `crates/retreat_engine/src/${file}.rs`),
  ...["animation_playback", "game_camera", "navigation", "record_store", "save_store", "sound_playback", "ui_grid", "ui_theme", "visuals"].map(
    (file) => `crates/retreat_engine_api/src/${file}.rs`,
  ),
  // Sandbox demos no network scenario plays.
  ...["greeting", "hud_boxes", "item_grids", "stripes_material", "ui_theme_demo"].map((file) => `sandbox/src/${file}.rs`),
  "**/*.md",
];
/** Watched by every network scenario. */
const NET_ALWAYS = [
  "Cargo.toml",
  "Cargo.lock",
  "crates/*/Cargo.toml",
  "crates/retreat_engine/src/**",
  "crates/retreat_engine_api/src/**",
  "sandbox/Cargo.toml",
  "sandbox/src/**",
  "sandbox/assets/sounds/**",
  "scripts/verify/network/run.mjs",
];
/** Only the browser build reads these; only the --served-page scenario serves the page natively. */
const BROWSER_ONLY = ["crates/retreat_engine/src/platform/wasm*.rs", "web/**", "scripts/web/**"];
const SERVED_PAGE_ONLY = ["crates/retreat_engine/src/platform/native_web_server.rs"];

/** The scripts a scenario plays: its folder (the boxes scenario: the root scripts, or `browser/`). */
function scenarioScripts(scenario, browser) {
  if (scenario !== "boxes") return [`scripts/verify/network/${scenario}/**`];
  return browser ? ["scripts/verify/network/browser/**"] : ["scripts/verify/network/*.cmds"];
}

/** A network scenario (native processes, or a browser client B), with the paths it watches. */
function networkCheck(name, scenario, { browser = false, servedPage = false } = {}) {
  const args = [...(scenario === "boxes" ? [] : ["--scenario", scenario]), ...(browser ? ["--browser"] : []), ...(servedPage ? ["--served-page"] : [])];
  const web = browser || servedPage;
  return {
    name: `net:${name}`,
    pool: "timing",
    needs: web ? ["build", "web_build"] : ["build"],
    run: ["node", "scripts/verify/network/run.mjs", ...args],
    whenChanged: {
      paths: [...NET_ALWAYS, ...scenarioScripts(scenario, browser), ...(web ? BROWSER_ONLY : [])],
      except: [...NET_NEVER, ...(web ? [] : BROWSER_ONLY), ...(servedPage ? [] : SERVED_PAGE_ONLY)],
    },
  };
}

/** The gates of the frozen Rust build: skipped when no Rust input changed (`scripts/checks/rust_inputs.mjs`). */
export const ENGINE_RUST_GATES = ["fmt", "build", "test", "clippy", "wasm32", "web_build", "verify:", "browser:", "net:"];

export const ENGINE_GATES = [
  ...cppGates({ verify: CPP_VERIFY_SCRIPTS, app: CPP_SANDBOX, simulationFolders: CPP_SIMULATION_FOLDERS,
    // storage.cmds writes the real save backend in `saves/`, as the Rust gate does.
    verifyUses: { storage: ["saves-folder"] } }),
  // A failing script fails the run (exit code 1 with the line and the reason), natively.
  {
    name: "cpp_verify_fails:cpp_fail_probe",
    pool: "native",
    needs: ["cpp_native"],
    run: ["node", "scripts/verify/expect_failure.mjs", "cpp_fail_probe.cmds:2:", CPP_SANDBOX, "--headless", "--commands", "scripts/verify/cpp_fail_probe.cmds"],
  },
  // A texture file changed while the app runs shows up in the picture (native only).
  {
    name: "cpp_verify:hot_reload",
    pool: "native",
    needs: ["cpp_native"],
    run: ["node", "scripts/verify/cpp_hot_reload.mjs", CPP_SANDBOX],
  },
  // The C++ page: the web-dev build (made by `cpp_web`) and index_cpp.html in one folder for the runner.
  { name: "cpp_web_page", pool: "tool", needs: ["cpp_web"], run: ["node", "scripts/web/build_web.mjs", "--cpp", "web-dev", "--no-build", "--out", CPP_WEB_DIR] },
  ...CPP_VERIFY_SCRIPTS.flatMap((stem) => [cppBrowserCheck(stem, "webgpu"), cppBrowserCheck(stem, "webgl2")]),
  cppPageInputCheck("devices", "cpp_input_page", "--real-input", "webgpu"),
  cppPageInputCheck("devices", "cpp_input_page", "--real-input", "webgl2"),
  cppPageInputCheck("pointer_lock", "cpp_pointer_lock", "--click-for-pointer-lock", "webgpu"),
  // Typing into a text field goes through the page's own <input>.
  cppPageInputCheck("text_field", "cpp_text_field_page", "--type-into-field", "webgpu", "Ada"),
  cppPageInputCheck("text_field", "cpp_text_field_page", "--type-into-field", "webgl2", "Ada"),
  // The canvas follows the browser window and the UI lays out again (the script waits for the new size).
  ...["webgpu", "webgl2"].map((backend) => ({
    name: `cpp_browser_resize:${backend}`,
    pool: "browser",
    needs: ["cpp_web_page"],
    run: ["node", RUNNER, "scripts/verify/cpp_ui_resize.cmds", "--web-dir", CPP_WEB_DIR, "--snapshot-dir", `target/snapshots/web_cpp_resize_${backend}`, "--timeout", "600", "--query", `gpu=${backend}`, "--resize-view-to", "900x600"],
  })),
  // The browser check of a failing script: the page reports `failed` and the runner exits 1.
  {
    name: "cpp_browser_fails:cpp_fail_probe",
    pool: "browser",
    needs: ["cpp_web_page"],
    run: ["node", "scripts/verify/expect_failure.mjs", "cpp_fail_probe.cmds:2:", "node", RUNNER, "scripts/verify/cpp_fail_probe.cmds", "--web-dir", CPP_WEB_DIR, "--snapshot-dir", "target/snapshots/web_cpp_fail", "--timeout", "600"],
  },
  // The C++ network transport between real processes and a browser, with loss, an outage and 32 clients (timed).
  {
    name: "cpp_net",
    pool: "timing",
    needs: ["cpp_native", "cpp_web"],
    run: ["node", "scripts/verify/cpp_net.mjs"],
    whenChanged: {
      paths: ["engine/retreat_engine_net/**", "engine/vcpkg.json", "scripts/verify/cpp_net.mjs", "scripts/verify/net_proxy.mjs", "scripts/web/browser_launch.mjs"],
    },
  },
  // A C++ server, a native client and the browser client playing together on 127.0.0.1 (timed: real time).
  {
    name: "cpp_net_game",
    pool: "timing",
    needs: ["cpp_native", "cpp_web_page"],
    run: ["node", "scripts/verify/cpp_net_game.mjs"],
    whenChanged: {
      paths: ["engine/retreat_engine_netcore/**", "engine/retreat_engine_physics*/**", "engine/retreat_engine_net/**", "engine/retreat_engine_api/**", "engine/retreat_engine_core/**", "engine/retreat_engine_platform/**", "engine/sandbox/**", "engine/retreat_engine_sandbox/**", "engine/CMakeLists.txt", "engine/CMakePresets.json", "engine/vcpkg.json", "engine/coresdk.pin", "web/index_cpp.html", "scripts/web/**", "engine/retreat_engine_site/**", "scripts/verify/cpp_net_game.mjs", "scripts/verify/cpp_net_game/**"],
    },
  },
  // A browser joining a C++ server through a locally run website, with a website outage (timed: real time).
  {
    name: "cpp_platform",
    pool: "timing",
    needs: ["cpp_native", "cpp_web_page"],
    run: ["node", "scripts/verify/cpp_platform.mjs"],
    whenChanged: {
      paths: ["engine/retreat_engine_site/**", "engine/retreat_engine_netcore/**", "engine/retreat_engine_net/**", "engine/retreat_engine_api/**", "engine/retreat_engine_core/**", "engine/retreat_engine_platform/**", "engine/CMakeLists.txt", "engine/CMakePresets.json", "engine/vcpkg.json", "engine/coresdk.pin", "web/index_cpp.html", "scripts/web/**", "scripts/verify/cpp_platform.mjs", "scripts/verify/cpp_platform/**"],
    },
  },
  { name: "fmt", pool: "tool", mode: "both", run: ["cargo", "fmt", "--all", "--check"] },
  { name: "node_tests", pool: "tool", run: ["node", "--test", "scripts/web/*.test.mjs", "scripts/checks/*.test.mjs", "scripts/dev/*.test.mjs"] },
  { name: "build", pool: "cargo", uses: ["target-debug"], run: ["cargo", "build", "-p", "retreat_sandbox"] },
  { name: "test", pool: "cargo", mode: "both", uses: ["target-debug"], run: ["cargo", "test", "--workspace"], fastArgs: ["--workspace"] },
  { name: "clippy", pool: "cargo", uses: ["target-debug"], run: ["cargo", "clippy", "--workspace", "--all-targets", "--", "-D", "warnings"] },
  // In --fast runs; a full run skips it: the web build compiles every crate for wasm32 (`coveredBy`).
  { name: "wasm32", pool: "cargo", mode: "both", coveredBy: "web_build", uses: ["target-wasm32-debug"], run: ["cargo", "check", "--workspace", "--target", "wasm32-unknown-unknown"] },
  { name: "web_build", pool: "cargo", uses: ["target-wasm32-web-dev"], run: ["bash", "scripts/web/build.sh"] },
  {
    each: { dir: "scripts/verify", suffix: ".cmds", exclude: ["cpp_*.cmds"] },
    name: "verify:{stem}",
    pool: "native",
    mode: "full",
    needs: ["build"],
    env: SANDBOX_ENV,
    run: [SANDBOX, "--headless", "--commands", "{file}"],
    // Both use the real save backend: files in `saves/` of the working directory.
    usesFor: { storage: ["saves-folder"], module_highscore: ["saves-folder"] },
  },
  // Builds with `cargo build` itself (a no-op after `build`) and swaps a texture file during the run.
  { name: "verify:hot_reload", pool: "native", needs: ["build"], uses: ["target-debug"], run: ["bash", "scripts/verify/hot_reload_texture.sh"] },
  browserCheck("audio", "scripts/verify/audio.cmds"),
  browserCheck("storage", "scripts/verify/storage.cmds"),
  browserCheck("item_grids", "scripts/verify/item_grids.cmds"),
  browserCheck("perf", "scripts/verify/perf.cmds"),
  browserCheck("hud_boxes", "scripts/verify/hud_boxes.cmds"),
  // Theme fonts over HTTP, gradients, borders and shadows in WebGL2.
  browserCheck("ui_theme", "scripts/verify/ui_theme.cmds"),
  browserCheck("cursor", "scripts/verify/cursor.cmds", ["--click-for-pointer-lock"]),
  browserCheck("text_field_page", "scripts/verify/browser/text_field_page.cmds", ["--type-into-field", "Ada"]),
  // The wasm-bindgen tests, in headless Chrome without a chromedriver (decided 2026-12-08: run_wasm_tests.mjs).
  { name: "browser:wasm_tests", pool: "browser", uses: ["target-wasm32-web-dev"], run: ["node", "scripts/web/run_wasm_tests.mjs"] },
  networkCheck("boxes", "boxes"),
  networkCheck("boxes_browser", "boxes", { browser: true }),
  networkCheck("players", "players"),
  networkCheck("players_browser", "players", { browser: true }),
  networkCheck("preset_players", "preset_players"),
  networkCheck("preset_players_browser", "preset_players", { browser: true }),
  networkCheck("walkers", "walkers"),
  networkCheck("walkers_browser", "walkers", { browser: true }),
  networkCheck("walkers_served_page", "walkers", { servedPage: true }),
];

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const code = await runChecks({
    root: ROOT,
    entries: ENGINE_GATES,
    frozenRust: ENGINE_RUST_GATES,
    argv: process.argv.slice(2),
    title: "engine checks",
    pictureFolders: ["target/snapshots", "target/snapshots/web"],
  });
  process.exit(code);
}
