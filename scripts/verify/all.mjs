#!/usr/bin/env node
// Every gate of the engine: a run starts only the automated tests (`TEST_GATES` in scripts/checks/lane_plan.mjs, the
// user's rule of 2026-12-17); the others run only when named (`--only`, `--fast --verify`). THE gate list of this repository (the one place;
// CLAUDE.md points here instead of repeating it). The runner and its options: scripts/checks/run_checks.mjs.
//
//   node scripts/verify/all.mjs                 the automated tests, once, when a task is finished
//   node scripts/verify/all.mjs --fast [--verify cpp_snapshot]   while working
//   node scripts/verify/all.mjs --list          the plan
//
// Lanes: `cpp` gates (C++ builds and tests, `scripts/checks/cpp_gates.mjs`) run one at a time; `native` verify
// scripts run the built sandbox directly; `browser` checks need the web page build (`cpp_web_page`);
// `timing` gates (the network scenarios) run last, one at a time; other lanes run below them in CPU priority (gate_priority.mjs).

import { resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { cppGates } from "../checks/cpp_gates.mjs";
import { runChecks } from "../checks/run_checks.mjs";
import { CPP_SIMULATION_FOLDERS, CPP_VERIFY_SCRIPTS } from "./cpp_lists.mjs";

const ROOT = resolve(fileURLToPath(import.meta.url), "..", "..", "..");
const RUNNER = "scripts/web/run_in_browser.mjs";
/** The C++ sandbox (native-debug build) that runs the C++ verify scripts. */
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

export const ENGINE_GATES = [
  ...cppGates({ verify: CPP_VERIFY_SCRIPTS, app: CPP_SANDBOX, simulationFolders: CPP_SIMULATION_FOLDERS,
    // storage.cmds writes the real save backend in `saves/`.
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
  { name: "node_tests", pool: "tool", run: ["node", "--test", "scripts/web/*.test.mjs", "scripts/checks/*.test.mjs"] },
];

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const code = await runChecks({
    root: ROOT,
    entries: ENGINE_GATES,
    argv: process.argv.slice(2),
    title: "engine checks",
    pictureFolders: ["target/snapshots/cpp"],
  });
  process.exit(code);
}
