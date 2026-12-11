// Gate lists: what a repository's full check runs (`scripts/verify/all.mjs` of each repository holds
// its list; this file reads and checks it). Pure: the file listing is passed in, so
// `gate_list.test.mjs` checks every rule without touching the disk.
//
// A gate list is an array of entries. An entry is either one gate:
//
//   { name: "clippy", pool: "cargo", run: ["cargo", "clippy", ...], uses: ["target-debug"] }
//
// or a family of gates, one per file of a folder (`each`):
//
//   { each: { dir: "scripts/verify", suffix: ".cmds", exclude: ["*_browser.cmds"] },
//     name: "verify:{stem}", pool: "native", needs: ["build"], run: [EXE, "--headless", "--commands", "{file}"],
//     usesFor: { storage: ["saves-folder"] } }
//
// `{file}` becomes the file's path relative to the repository (forward slashes), `{stem}` its name
// without the suffix. `usesFor` adds resources to the gates of the named stems.
//
// Gate fields (every other key is refused, so a typo fails loudly):
// - name: unique, letters, digits and `_ : . -`; shown in the summary and names the log file.
// - pool: which lane it runs in (POOLS below). Pools have a size (how many at once) set by the runner.
// - run: the command and its arguments. `node` runs the same Node as the runner.
// - needs: gates that must pass first (a failed or skipped need skips this gate).
// - uses: exclusive resources: two gates that use one resource never run at once (e.g. Cargo's
//   lock on target/debug, the sandbox's `saves` folder).
// - mode: "full" (default: only the full check), "fast" (only `--fast`), "both".
// - minRisk: "low" | "medium" | "high": the lowest finished-task risk that runs it, when that differs
//   from its pool's (`RISK_POOLS` in lane_plan.mjs).
// - lowWhenChanged: { paths: [patterns], except: [patterns] }: a gate whose `minRisk` is above the run's risk
//   still runs when a changed file matches (the C++ release lane: medium risk, but low when a simulation-math
//   folder changed; engine CLAUDE.md, "One check runner"). Unknown changes (git cannot tell) run it too.
// - fastArgs: in `--fast`, the arguments after `--` replace these trailing arguments of `run`
//   (e.g. `cargo test --workspace` becomes `cargo test -p retreat_engine art_zones`).
// - env: extra environment variables.
// - whenChanged: { paths: [patterns], except: [patterns] } (timing gates only): the gate runs only when
//   a file changed against the base (`--base`, default origin/main) matches a pattern and no `except`
//   pattern (`timing_selection.mjs`; the user's rule of 2026-12-08: timing checks run only when the
//   change can affect what they prove). `--timing all` runs them anyway, `--timing none` never.
// - skipUnless: { run: [...], match: "<regular expression>", reason: "<text>" } (timing gates only):
//   the gate runs only when the command's output matches (Dungeon-Crawler's `when_needed.mjs`, its one
//   rule for its timing checks).
// - coveredBy: "<gate>": when that gate is in the same run, this one is skipped and the run says so
//   (the wasm32 check is covered by the web build, which compiles every crate for wasm32: decided
//   2026-12-08 with the orchestrator; in `--fast` runs and CI there is no web build, so it runs).
// - timeoutSeconds: the gate is ended (with its whole process tree) after this long. Default 1800, cargo
//   gates 7200 (CARGO_TIMEOUT_SECONDS: a build from nothing beside two others took over 30 minutes), cpp
//   gates 14400 (CPP_TIMEOUT_SECONDS: they may wait for another session's vcpkg install, 48 min seen,
//   before a dependency build of their own).

import { RISK_LEVELS } from "./lane_plan.mjs";

/** The lanes a gate can run in. `timing` gates run last, one at a time (normal CPU priority; every other lane runs below it). */
export const POOLS = ["tool", "cargo", "cpp", "native", "browser", "timing"];
export const MODES = ["full", "fast", "both"];
export const DEFAULT_TIMEOUT_SECONDS = 1800;
export const CARGO_TIMEOUT_SECONDS = 7200;
export const CPP_TIMEOUT_SECONDS = 14400;
const POOL_TIMEOUTS = { cargo: CARGO_TIMEOUT_SECONDS, cpp: CPP_TIMEOUT_SECONDS };

const GATE_KEYS = ["name", "pool", "run", "needs", "uses", "mode", "fastArgs", "env", "whenChanged", "skipUnless", "coveredBy", "timeoutSeconds", "minRisk", "lowWhenChanged"];
const EACH_KEYS = [...GATE_KEYS, "each", "usesFor"];
const NAME_PATTERN = /^[A-Za-z0-9_:.-]+$/;

/** Throws a gate-list error that says which entry is wrong and how to fix it. */
function refuse(where, message) {
  throw new Error(`gate list: ${where}: ${message}`);
}

/** Whether `fileName` matches a pattern with `*` wildcards only (`*_browser.cmds`). */
export function matchesWildcard(fileName, pattern) {
  const escaped = pattern.replace(/[.+?^${}()|[\]\\]/g, "\\$&").replace(/\*/g, ".*");
  return new RegExp(`^${escaped}$`).test(fileName);
}

/** Replaces `{file}` and `{stem}` in a string. */
function fill(text, file, stem) {
  return typeof text === "string" ? text.replaceAll("{file}", file).replaceAll("{stem}", stem) : text;
}

function checkKeys(entry, allowed, where) {
  for (const key of Object.keys(entry)) {
    if (!allowed.includes(key)) refuse(where, `unknown field "${key}" (allowed: ${allowed.join(", ")})`);
  }
}

/** Checks one gate's fields and fills in the defaults. */
function normalizeGate(gate, where) {
  if (typeof gate.name !== "string" || !NAME_PATTERN.test(gate.name)) {
    refuse(where, `name ${JSON.stringify(gate.name)} must be letters, digits and _ : . - only`);
  }
  const at = `gate "${gate.name}"`;
  if (!POOLS.includes(gate.pool)) refuse(at, `pool ${JSON.stringify(gate.pool)} must be one of ${POOLS.join(", ")}`);
  if (!Array.isArray(gate.run) || gate.run.length === 0 || !gate.run.every((part) => typeof part === "string")) {
    refuse(at, "run must be a non-empty array of strings (the command and its arguments)");
  }
  const mode = gate.mode ?? "full";
  if (!MODES.includes(mode)) refuse(at, `mode ${JSON.stringify(mode)} must be one of ${MODES.join(", ")}`);
  for (const list of ["needs", "uses", "fastArgs"]) {
    if (gate[list] !== undefined && !(Array.isArray(gate[list]) && gate[list].every((item) => typeof item === "string"))) {
      refuse(at, `${list} must be an array of strings`);
    }
  }
  if (gate.fastArgs) {
    const tail = gate.run.slice(gate.run.length - gate.fastArgs.length);
    if (tail.join("\u0000") !== gate.fastArgs.join("\u0000")) {
      refuse(at, `fastArgs ${JSON.stringify(gate.fastArgs)} must be the last arguments of run`);
    }
  }
  if (gate.skipUnless !== undefined) {
    const condition = gate.skipUnless;
    if (!Array.isArray(condition.run) || typeof condition.match !== "string" || typeof condition.reason !== "string") {
      refuse(at, "skipUnless needs run (array), match (regular expression text) and reason (text)");
    }
  }
  if (gate.whenChanged !== undefined) {
    const { paths, except = [], ...extra } = gate.whenChanged;
    const strings = (list) => Array.isArray(list) && list.every((item) => typeof item === "string");
    if (!strings(paths) || paths.length === 0 || !strings(except) || Object.keys(extra).length > 0) {
      refuse(at, "whenChanged needs paths (a non-empty array of patterns) and optionally except (an array of patterns)");
    }
  }
  if (gate.lowWhenChanged !== undefined) {
    const { paths, except = [], ...extra } = gate.lowWhenChanged;
    const strings = (list) => Array.isArray(list) && list.every((item) => typeof item === "string");
    if (!strings(paths) || paths.length === 0 || !strings(except) || Object.keys(extra).length > 0) {
      refuse(at, "lowWhenChanged needs paths (a non-empty array of patterns) and optionally except (an array of patterns)");
    }
    if (gate.minRisk === undefined) refuse(at, "lowWhenChanged lowers a minRisk: give the gate a minRisk");
  }
  if ((gate.whenChanged !== undefined || gate.skipUnless !== undefined) && gate.pool !== "timing") {
    refuse(at, "only timing gates may be skipped by what changed (fast checks always run: the root CLAUDE.md)");
  }
  const timeoutSeconds = gate.timeoutSeconds ?? (POOL_TIMEOUTS[gate.pool] ?? DEFAULT_TIMEOUT_SECONDS);
  if (gate.minRisk !== undefined && !RISK_LEVELS.includes(gate.minRisk)) refuse(at, `minRisk ${JSON.stringify(gate.minRisk)} must be one of ${RISK_LEVELS.join(", ")}`);
  if (!(Number.isFinite(timeoutSeconds) && timeoutSeconds > 0)) refuse(at, "timeoutSeconds must be a positive number");
  return {
    name: gate.name,
    pool: gate.pool,
    run: [...gate.run],
    needs: [...(gate.needs ?? [])],
    uses: [...(gate.uses ?? [])],
    mode,
    fastArgs: gate.fastArgs ? [...gate.fastArgs] : null,
    env: { ...(gate.env ?? {}) },
    whenChanged: gate.whenChanged ? { paths: [...gate.whenChanged.paths], except: [...(gate.whenChanged.except ?? [])] } : null,
    skipUnless: gate.skipUnless ? { ...gate.skipUnless } : null,
    coveredBy: gate.coveredBy ?? null,
    timeoutSeconds,
    minRisk: gate.minRisk ?? null,
    lowWhenChanged: gate.lowWhenChanged ? { paths: [...gate.lowWhenChanged.paths], except: [...(gate.lowWhenChanged.except ?? [])] } : null,
  };
}

/** Expands an `each` entry into one gate per matching file, sorted by file name. */
function expandEach(entry, index, listFiles) {
  const where = `entry ${index} (each ${JSON.stringify(entry.each?.dir)})`;
  checkKeys(entry, EACH_KEYS, where);
  const { dir, suffix, exclude = [] } = entry.each ?? {};
  if (typeof dir !== "string" || typeof suffix !== "string") refuse(where, "each needs dir and suffix");
  const files = listFiles(dir)
    .filter((file) => file.endsWith(suffix))
    .filter((file) => !exclude.some((pattern) => matchesWildcard(file, pattern)))
    .sort();
  if (files.length === 0) refuse(where, `no file in ${dir} ends with ${suffix}; check dir, suffix and exclude`);
  const usesFor = entry.usesFor ?? {};
  const stems = files.map((file) => file.slice(0, -suffix.length));
  for (const stem of Object.keys(usesFor)) {
    if (!stems.includes(stem)) refuse(where, `usesFor names "${stem}", which is not one of its files`);
  }
  return files.map((file, position) => {
    const stem = stems[position];
    const path = `${dir.replace(/\\/g, "/").replace(/\/$/, "")}/${file}`;
    const { each: _each, usesFor: _usesFor, ...template } = entry;
    const gate = {
      ...template,
      name: fill(template.name, path, stem),
      run: template.run.map((part) => fill(part, path, stem)),
      uses: [...(template.uses ?? []), ...(usesFor[stem] ?? [])],
    };
    return normalizeGate(gate, `${where}, file ${file}`);
  });
}

/**
 * Reads a gate list: expands `each` entries (`listFiles(dir)` gives the file names in a folder),
 * checks every field, unique names and that every `needs` names a gate of the list. Returns the gates
 * in list order. Throws an error naming the entry and what to fix.
 */
export function expandGateList(entries, listFiles) {
  if (!Array.isArray(entries)) refuse("the list", "must be an array of entries");
  const gates = [];
  entries.forEach((entry, index) => {
    if (entry === null || typeof entry !== "object") refuse(`entry ${index}`, "must be an object");
    if (entry.each !== undefined) {
      gates.push(...expandEach(entry, index, listFiles));
    } else {
      checkKeys(entry, GATE_KEYS, `entry ${index} (${JSON.stringify(entry.name)})`);
      gates.push(normalizeGate(entry, `entry ${index}`));
    }
  });
  const names = new Set();
  for (const gate of gates) {
    if (names.has(gate.name)) refuse(`gate "${gate.name}"`, "the name is used twice; names must be unique");
    names.add(gate.name);
  }
  for (const gate of gates) {
    for (const need of gate.needs) {
      if (!names.has(need)) refuse(`gate "${gate.name}"`, `needs "${need}", which is not in the list`);
      if (need === gate.name) refuse(`gate "${gate.name}"`, "needs itself");
    }
    if (gate.coveredBy !== null && (!names.has(gate.coveredBy) || gate.coveredBy === gate.name)) {
      refuse(`gate "${gate.name}"`, `coveredBy "${gate.coveredBy}" must name another gate in the list`);
    }
  }
  findCycle(gates);
  return gates;
}

/** Throws when `needs` form a cycle (it would never start). */
function findCycle(gates) {
  const byName = new Map(gates.map((gate) => [gate.name, gate]));
  const state = new Map();
  const visit = (name, path) => {
    if (state.get(name) === "done") return;
    if (state.get(name) === "visiting") refuse(`gate "${name}"`, `needs form a cycle: ${[...path, name].join(" -> ")}`);
    state.set(name, "visiting");
    for (const need of byName.get(name).needs) visit(need, [...path, name]);
    state.set(name, "done");
  };
  for (const gate of gates) visit(gate.name, []);
}
