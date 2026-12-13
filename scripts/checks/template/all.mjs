#!/usr/bin/env node
// TEMPLATE: copy to `<repository>/scripts/verify/all.mjs` and edit the gate list. It is the repository's
// whole check (the check queue runs exactly `node scripts/verify/all.mjs`). Options and lanes: the
// engine's `scripts/checks/run_checks.mjs`; gate fields: `scripts/checks/gate_list.mjs`.
//
//   node scripts/verify/all.mjs [--risk low|medium]     finished-task check
//   node scripts/verify/all.mjs --fast                  formats and the tests of what changed
//
// The repository needs: a gitignored `target/` (check logs land in `target/checks/`), and for the C++
// gates `scripts/cpp/cpp.mjs`, the fixed shim (copy CoreSDK's `scripts/cpp/cpp.mjs`, set `CPP_FOLDER`) plus
// `<C++ folder>/coresdk.pin`, `CMakePresets.json`, `vcpkg.json` and the root `.clang-format`/`.clang-tidy`
// (`cpp.mjs sync-config`); it builds in `<C++ folder>/build/` (Retreat-CoreSDK `CLAUDE.md`, "C++ tooling").
// Until the repository has C++, delete `...cppGates()`; after the Rust to C++ cutover, delete the Rust gates.
// `RUST_GATES` names the Rust gates: while Rust is frozen they are skipped when no Rust input changed (engine
// `scripts/checks/rust_inputs.mjs`). A repository whose Rust is not frozen leaves `frozenRust` out.
// List every Rust gate of the repository, and first check that its Rust tests read none of the
// `NOT_RUST_INPUTS` paths (Dungeon-Crawler's read every `.cmds` under `scripts/`, `cpp_*` included).
// `cppGates({ simulationMath: [paths] })` lists the folders whose change runs the release tests at low risk.

import { existsSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const SELF = fileURLToPath(import.meta.url);
const ROOT = resolve(SELF, "..", "..", "..");

/**
 * The shared runner's folder: `RETREAT_CHECKS_DIR` (the check queue sets it), else the engine checkout
 * beside this repository or beside a parent of it (a session worktree is a few folders down).
 */
function checksFolder() {
  const set = process.env.RETREAT_CHECKS_DIR;
  if (set && existsSync(join(set, "run_checks.mjs"))) return set;
  for (let folder = ROOT; folder !== dirname(folder); folder = dirname(folder)) {
    const found = join(folder, "Retreat-Engine-3D", "scripts", "checks");
    if (existsSync(join(found, "run_checks.mjs"))) return found;
  }
  throw new Error(`no check runner: clone Retreat-Engine-3D beside ${ROOT} or set RETREAT_CHECKS_DIR to its scripts/checks`);
}

const load = (file) => import(pathToFileURL(join(checksFolder(), file)).href);
const { cppGates } = await load("cpp_gates.mjs");

export const RUST_GATES = ["fmt", "test", "clippy", "wasm32"];

export const GATES = [
  { name: "fmt", pool: "tool", mode: "both", run: ["cargo", "fmt", "--all", "--check"] },
  { name: "test", pool: "cargo", mode: "both", uses: ["target-debug"], run: ["cargo", "test", "--workspace"], fastArgs: ["--workspace"] },
  { name: "clippy", pool: "cargo", uses: ["target-debug"], run: ["cargo", "clippy", "--workspace", "--all-targets", "--", "-D", "warnings"] },
  { name: "wasm32", pool: "cargo", mode: "both", uses: ["target-wasm32-debug"], run: ["cargo", "check", "--workspace", "--target", "wasm32-unknown-unknown"] },
  ...cppGates(),
];

if (process.argv[1] && resolve(process.argv[1]) === SELF) {
  const { runChecks } = await load("run_checks.mjs");
  process.exit(await runChecks({ root: ROOT, entries: GATES, frozenRust: RUST_GATES, argv: process.argv.slice(2), title: "checks" }));
}
