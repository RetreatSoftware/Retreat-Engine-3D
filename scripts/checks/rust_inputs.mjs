// While Rust is frozen for the C++ migration (root CLAUDE.md, "C++ rules"), a run whose changed files hold no
// Rust input skips the repository's Rust gates. This file is the one definition of "Rust input" and of the
// decision. A repository opts in by naming its Rust gates (`frozenRust` of `runChecks`); one that does not (the
// website) always runs them. Pure: `rust_inputs.test.mjs` checks every rule.
//
//   --rust auto   (default) Rust gates run only when a changed file is a Rust input (or git cannot tell)
//   --rust all    Rust gates run whatever changed

import { matchesSelector } from "./lane_plan.mjs";
import { pathMatches } from "./timing_selection.mjs";

export const RUST_MODES = ["auto", "all"];

/** Always a Rust input, wherever it lies (also inside a folder of `NOT_RUST_INPUTS`). */
const ALWAYS_RUST_INPUTS = ["**/*.rs", "**/Cargo.toml", "**/Cargo.lock", "**/rust-toolchain", "**/rust-toolchain.toml", "**/.cargo/**", "**/clippy.toml", "**/rustfmt.toml"];

/**
 * The paths no Rust build, test, verify script or check reads. A path that is not listed counts as a Rust
 * input, so a new or unknown file runs the Rust gates. Add a path only after checking that no Rust gate
 * reads it, directly or through a script it runs, in every repository that passes `frozenRust`.
 */
export const NOT_RUST_INPUTS = [
  // Only these documents: Dungeon-Crawler's Rust tests read other `.md` files (`include_str!`).
  "**/CLAUDE.md",
  "**/README.md",
  // The C++ folders of the repositories (root CLAUDE.md, "C++ rules") and the C++ tooling.
  "engine/**",
  "cpp/**",
  "modules/**",
  "forge/**",
  "game/**",
  "scripts/cpp/**",
  ".clang-format",
  ".clang-tidy",
  // CI runs Cargo itself; no local gate reads the workflow files.
  ".github/**",
  // Reference output of the frozen Rust build: the C++ tests read it, no Rust test does.
  "migration/**",
  // C++ verify scripts, their lists and helpers (the Rust `.cmds` family excludes `cpp_*.cmds`).
  "scripts/verify/cpp_*",
  // Scenario folders of C++ verify scripts (`cpp_net_game/`, `cpp_platform/`, `cpp_net_movement/`): `*` above does not cross `/`.
  "scripts/verify/cpp_*/**",
  "scripts/verify/net_proxy.mjs",
  "scripts/verify/expect_failure.mjs",
  // The C++ page and its build (`build_web.mjs` loads it only for `--cpp`).
  "web/index_cpp.html",
  "scripts/web/build_web_cpp.mjs",
  "scripts/web/build_web_cpp.test.mjs",
  // C++ gate definitions.
  "scripts/checks/cpp_gates.mjs",
  "scripts/checks/cpp_gates.test.mjs",
  "scripts/checks/libm_scan.mjs",
  "scripts/checks/libm_scan.test.mjs",
];

/** True when a change to this repository path (forward slashes) can change what a Rust gate does. */
export function isRustInput(path) {
  const matches = (patterns) => patterns.some((pattern) => pathMatches(path, pattern));
  return matches(ALWAYS_RUST_INPUTS) || !matches(NOT_RUST_INPUTS);
}

/**
 * Whether the Rust gates run: `{ run, reason }`. `changed` is the list of files changed against `base`, or
 * `{ error }` when git could not tell (then they run: never skip on doubt).
 */
export function rustDecision(changed, mode, base) {
  if (mode === "all") return { run: true, reason: "--rust all" };
  if (!Array.isArray(changed)) return { run: true, reason: `changed files unknown (${changed.error}), so the Rust gates run` };
  const inputs = changed.filter(isRustInput);
  if (inputs.length > 0) return { run: true, reason: `Rust input changed: ${inputs.slice(0, 3).join(", ")}${inputs.length > 3 ? ` and ${inputs.length - 3} more` : ""}` };
  return { run: false, reason: `Rust is frozen and none of the ${changed.length} files changed against ${base} is a Rust input (--rust all runs them)` };
}

/**
 * The names of the selected gates to skip when the decision is "skip". `frozenRust` names the repository's
 * Rust gates (names or `prefix:`); `requested` names gates the caller asked for by name (`--verify`, `--only`):
 * they and what they need run. Throws on a selector that matches no gate of `all`, and on a gate outside
 * `frozenRust` that needs one inside it (it would silently never run).
 */
export function rustGatesToSkip(all, selected, frozenRust, requested = []) {
  for (const selector of frozenRust) {
    if (!all.some((gate) => matchesSelector(gate.name, [selector]))) throw new Error(`frozenRust ${selector}: no gate is called that`);
  }
  const isRust = (name) => matchesSelector(name, frozenRust);
  for (const gate of all) {
    const need = isRust(gate.name) ? undefined : gate.needs.find(isRust);
    if (need) throw new Error(`gate "${gate.name}" needs the Rust gate "${need}": add it to frozenRust, or drop the need`);
  }
  const byName = new Map(all.map((gate) => [gate.name, gate]));
  const kept = new Set();
  const keep = (name) => {
    if (kept.has(name)) return;
    kept.add(name);
    byName.get(name).needs.forEach(keep);
  };
  for (const gate of selected) if (matchesSelector(gate.name, requested)) keep(gate.name);
  return selected.map((gate) => gate.name).filter((name) => isRust(name) && !kept.has(name));
}
