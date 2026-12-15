// The shared check runner: runs a repository's gate list (`scripts/verify/all.mjs` of each
// repository) in parallel lanes, prints a line per gate and a summary with times, and exits 1 naming
// every failed gate and its log. Dungeon-Crawler loads this file from the engine checkout its
// Cargo.lock pins (`engine_checkout.mjs`), as it does `run_in_browser.mjs`.
//
//   node scripts/verify/all.mjs                       the full check (every gate), before a commit
//   node scripts/verify/all.mjs --risk low|medium     a lighter finished-task check (`RISK_POOLS` in
//                                                     lane_plan.mjs; the check queue passes the submission's risk)
//   node scripts/verify/all.mjs --fast [-- <args>]    fmt and the tests while working; <args> replace the
//                                                     test gate's default arguments (a package, a filter)
//   node scripts/verify/all.mjs --fast --verify <n>   ... plus the build and the named verify script(s)
//   node scripts/verify/all.mjs --only <names>        only these gates (and what they need); `browser:` is a prefix
//   node scripts/verify/all.mjs --skip <names>        all but these
//   node scripts/verify/all.mjs --list                print the plan, run nothing
//   --jobs-native <n> --jobs-browser <n> --jobs-cpp <n> --jobs-timing <n>   lane sizes (defaults below)
//   --keep-going                                      run the timing gates even after a failure
//   --timing auto|all|none                            timing gates by what changed (default), all, or none
//   --base <ref>                                      what "changed" is measured against (default origin/main)
//   --rust auto|all                                   Rust gates only when a Rust input changed (default), or
//                                                     always (`rust_inputs.mjs`; only in a repository that
//                                                     passes `frozenRust`, and not with --only)
//
// Before building, folders over their size limit are cleaned (`target_size.mjs`: target/ and the C++
// build folders).
//
// Logs: target/checks/<gate>.log (`:` becomes `-`), the summary in target/checks/summary.txt, each
// passed gate's time in target/checks/durations.json (the next run starts the longest first).
// How gates are chosen and ordered: `lane_plan.mjs`. The gate list format: `gate_list.mjs`. CPU priority of
// the gates (no lock: the OS serves timing gates first): `gate_priority.mjs`. Which timing gates run:
// `timing_selection.mjs`.

import { spawn, spawnSync } from "node:child_process";
import { createWriteStream, existsSync, mkdirSync, readFileSync, readdirSync, unlinkSync, writeFileSync } from "node:fs";
import { availableParallelism } from "node:os";
import { join } from "node:path";

import { POOLS, expandGateList } from "./gate_list.mjs";
import { applyGatePriority } from "./gate_priority.mjs";
import { pruneCppBuilds, pruneTarget } from "./target_size.mjs";
import { RUST_MODES, rustDecision, rustGatesToSkip } from "./rust_inputs.mjs";
import { RISK_LEVELS, blockedGates, commandFor, coveredGates, gatesToStart, selectGates } from "./lane_plan.mjs";
import { DEFAULT_BASE, TIMING_MODES, changedFiles, timingDecision } from "./timing_selection.mjs";

/** Browser checks at once (measured by Dungeon-Crawler on 2026-12-08: 4 as fast as 6, 8 failed). */
export const DEFAULT_BROWSER_JOBS = 4;
/** C++ build gates at once: one (each ninja run already uses half the threads; `cpp_gates.mjs`). */
export const DEFAULT_CPP_JOBS = 1;
/** Timing gates at once: one (measured 2026-12-10 on a quiet PC, Dungeon-Crawler: with two at once the
 * browser full loop missed its trade beside the native full loop; they measure real-time play). */
export const DEFAULT_TIMING_JOBS = 1;
const HEARTBEAT_MS = 60_000;

/**
 * Native verify scripts at once, from the CPU count: a third of the hardware threads (4 on the
 * 12-thread development PC). Measured 2026-12-08: see "Fast check runner" in the root CLAUDE.md.
 */
export function defaultNativeJobs(threads = availableParallelism()) {
  return Math.max(1, Math.floor(threads / 3));
}

/** Reads the runner's options. Pure; throws with the usage on a bad option. */
export function parseCheckArguments(argv) {
  const options = {
    fast: false,
    verify: [],
    only: null,
    skip: [],
    list: false,
    keepGoing: false,
    jobsNative: defaultNativeJobs(),
    jobsBrowser: DEFAULT_BROWSER_JOBS,
    jobsTiming: DEFAULT_TIMING_JOBS,
    jobsCpp: DEFAULT_CPP_JOBS,
    timing: "auto",
    base: DEFAULT_BASE,
    rust: "auto",
    passedArgs: null,
    risk: "high",
  };
  const separator = argv.indexOf("--");
  const own = separator < 0 ? argv : argv.slice(0, separator);
  if (separator >= 0) options.passedArgs = argv.slice(separator + 1);
  const value = (index, option) => {
    const found = own[index];
    if (found === undefined || found.startsWith("--")) throw new Error(`${option} needs a value`);
    return found;
  };
  const list = (text) => text.split(",").map((item) => item.trim()).filter(Boolean);
  const count = (text, option) => {
    const number = Number(text);
    if (!Number.isInteger(number) || number < 1) throw new Error(`${option} needs a whole number of at least 1`);
    return number;
  };
  for (let index = 0; index < own.length; index += 1) {
    const option = own[index];
    if (option === "--fast") options.fast = true;
    else if (option === "--list") options.list = true;
    else if (option === "--keep-going") options.keepGoing = true;
    // `--verify outfit` names the verify script `verify:outfit`.
    else if (option === "--verify") options.verify = list(value(++index, option)).map((name) => (name.includes(":") ? name : `verify:${name}`));
    else if (option === "--only") options.only = list(value(++index, option));
    else if (option === "--skip") options.skip = list(value(++index, option));
    else if (option === "--jobs-native") options.jobsNative = count(value(++index, option), option);
    else if (option === "--jobs-browser") options.jobsBrowser = count(value(++index, option), option);
    else if (option === "--jobs-timing") options.jobsTiming = count(value(++index, option), option);
    else if (option === "--jobs-cpp") options.jobsCpp = count(value(++index, option), option);
    else if (option === "--base") options.base = value(++index, option);
    else if (option === "--rust") {
      options.rust = value(++index, option);
      if (!RUST_MODES.includes(options.rust)) throw new Error(`--rust needs one of ${RUST_MODES.join(", ")}`);
    } else if (option === "--risk") {
      options.risk = value(++index, option);
      if (!RISK_LEVELS.includes(options.risk)) throw new Error(`--risk needs one of ${RISK_LEVELS.join(", ")} (how to choose: root CLAUDE.md, "When to run which checks")`);
    } else if (option === "--timing") {
      options.timing = value(++index, option);
      if (!TIMING_MODES.includes(options.timing)) throw new Error(`--timing needs one of ${TIMING_MODES.join(", ")}`);
    } else throw new Error(`unknown option ${option} (see the header of scripts/checks/run_checks.mjs)`);
  }
  if (options.verify.length > 0 && !options.fast) throw new Error("--verify goes with --fast (a full check runs every verify script)");
  if (options.passedArgs !== null && !options.fast) throw new Error("arguments after -- go with --fast (they replace the test gate's arguments)");
  if (options.only && options.fast) throw new Error("--only and --fast do not go together; use one");
  if (options.risk !== "high" && (options.fast || options.only)) throw new Error("--risk picks a finished-task check; it does not go with --fast or --only");
  return options;
}

/** Git for Windows' bash, never WSL's `bash.exe` in System32 (which cannot see this checkout's tools). */
function resolveCommand(command) {
  if (command === "node") return process.execPath;
  if (command === "bash" && process.platform === "win32") {
    for (const candidate of ["C:\\Program Files\\Git\\bin\\bash.exe", "C:\\Program Files (x86)\\Git\\bin\\bash.exe"]) {
      if (existsSync(candidate)) return candidate;
    }
  }
  return command;
}

/** Ends a process and everything it started (on Windows only a tree kill ends Chrome or a Cargo child). */
function killTree(child) {
  if (child.exitCode !== null || child.signalCode !== null) return;
  if (process.platform === "win32") spawnSync("taskkill", ["/PID", String(child.pid), "/T", "/F"], { stdio: "ignore", windowsHide: true });
  else child.kill("SIGKILL");
}

function logFileName(gateName) {
  return `${gateName.replace(/[^A-Za-z0-9_.-]/g, "-")}.log`;
}

/** The last line of a log that says what went wrong, for the FAIL line. */
function failureHint(logPath) {
  try {
    const lines = readFileSync(logPath, "utf8").split(/\r?\n/).filter((line) => line.trim() !== "");
    const telling = [...lines].reverse().find((line) => /FAIL|error|panicked|failed/i.test(line));
    return (telling ?? lines.at(-1) ?? "no output").trim().slice(0, 240);
  } catch {
    return "no log";
  }
}

/**
 * Says how a gate's process ended, for the failure line. A process that crashes or is killed prints nothing, so
 * the last log line alone hid the cause (2026-12-15: a verify script stored its last snapshot and then "failed"
 * with only that line). `code` is null when a signal ended it; Windows reports a crash as a large exit code
 * (for example 0xC0000005, a memory access violation).
 */
export function describeExit(code, signal) {
  if (signal) return `killed by signal ${signal}`;
  if (code === null || code === undefined) return "ended without an exit code";
  const hex = code > 255 || code < 0 ? ` (0x${(code >>> 0).toString(16).toUpperCase()})` : "";
  return `exit code ${code}${hex}`;
}

/** The failure line of a gate whose process ended on its own with a non-zero exit: the exit first, then the log's telling line. */
export function failureNote(code, signal, hint) {
  return `${describeExit(code, signal)}; last log line: ${hint}`;
}

function readDurations(file) {
  try {
    return JSON.parse(readFileSync(file, "utf8"));
  } catch {
    return {};
  }
}

/**
 * Decides every selected timing gate (`timing_selection.mjs`, then its `skipUnless`, whose command may
 * name the base as `{base}`): returns gate name -> `{ run, reason }` or `{ error }`.
 */
function evaluateConditions(gates, root, options) {
  const outputs = new Map();
  const results = new Map();
  const timingGates = gates.filter((gate) => gate.pool === "timing");
  const changed = options.timing === "auto" && timingGates.some((gate) => gate.whenChanged) ? changedFiles(root, options.base) : [];
  for (const gate of timingGates) {
    const decision = timingDecision(gate, changed, options.timing);
    results.set(gate.name, decision);
    if (!decision.run || options.timing !== "auto" || !gate.skipUnless) continue;
    const run = gate.skipUnless.run.map((part) => part.replaceAll("{base}", options.base));
    const key = run.join("\u0000");
    if (!outputs.has(key)) {
      const [command, ...args] = run;
      const done = spawnSync(resolveCommand(command), args, { cwd: root, encoding: "utf8", maxBuffer: 64 * 1024 * 1024, windowsHide: true });
      outputs.set(key, done.error || done.status !== 0 ? { error: `${run.join(" ")} failed: ${done.error?.message ?? done.stderr}` } : { text: done.stdout });
    }
    const output = outputs.get(key);
    if (output.error) results.set(gate.name, { error: output.error });
    else if (new RegExp(gate.skipUnless.match, "m").test(output.text)) results.set(gate.name, { run: true, reason: `${run.join(" ")} says ${gate.skipUnless.match}` });
    else results.set(gate.name, { run: false, reason: gate.skipUnless.reason });
  }
  return results;
}

/** Prints which timing gates run and why (the decisions of `evaluateConditions`). */
function printTimingDecisions(conditions, options, print) {
  if (conditions.size === 0) return;
  print(`timing gates (--timing ${options.timing}, changes against ${options.base}):`);
  for (const [name, condition] of conditions) {
    const verdict = condition.error ? "FAIL" : condition.run ? "run " : "skip";
    print(`  ${verdict} ${name}: ${condition.error ?? condition.reason}`);
  }
}

/** Removes the PNG files directly in each folder, so a run's pictures are all its own. */
function removePictures(root, folders) {
  let removed = 0;
  for (const folder of folders) {
    const path = join(root, folder);
    if (!existsSync(path)) continue;
    for (const file of readdirSync(path)) {
      if (file.endsWith(".png")) {
        unlinkSync(join(path, file));
        removed += 1;
      }
    }
  }
  return removed;
}

function countPictures(root, folders) {
  return folders.map((folder) => {
    const path = join(root, folder);
    const count = existsSync(path) ? readdirSync(path).filter((file) => file.endsWith(".png")).length : 0;
    return `${folder} ${count}`;
  });
}

function formatSeconds(seconds) {
  return seconds >= 60 ? `${Math.floor(seconds / 60)} min ${String(seconds % 60).padStart(2, "0")} s` : `${seconds} s`;
}

/**
 * Runs a repository's checks. `root` is the repository, `entries` its gate list, `title` names it in
 * every line, `pictureFolders` are emptied of PNGs before a full run and counted after, and
 * `frozenRust` names the Rust gates skipped when no Rust input changed (`rust_inputs.mjs`).
 * Returns the exit code (0 when every selected gate passed or was skipped by its condition).
 */
export async function runChecks({ root, entries, argv, title, pictureFolders = [], frozenRust = [] }) {
  const print = (line) => console.log(`${title}: ${line}`);
  let options;
  let gates;
  // The Rust gates this run leaves out, and why (empty when they run).
  let rustSkipped = new Set();
  let rustReason = "";
  try {
    options = parseCheckArguments(argv);
    const all = expandGateList(entries, (dir) => readdirSync(join(root, dir)));
    // Only a full-check run reads the changes for this (a gate's `lowWhenChanged`).
    const needsChanges = !options.fast && !options.only && all.some((gate) => gate.lowWhenChanged);
    const changed = needsChanges ? changedFiles(root, options.base) : null;
    gates = selectGates(all, { ...options, changed });
    // `--only` names its gates, so it runs them whatever changed.
    if (frozenRust.length > 0 && !options.only) {
      const toSkip = rustGatesToSkip(all, gates, frozenRust, options.verify);
      const decision = rustDecision(options.rust === "all" ? [] : changedFiles(root, options.base), options.rust, options.base);
      rustReason = decision.reason;
      if (!decision.run) rustSkipped = new Set(toSkip);
    }
    for (const gate of gates) {
      if (gate.lowWhenChanged && RISK_LEVELS.indexOf(gate.minRisk) > RISK_LEVELS.indexOf(options.risk)) {
        print(`${gate.name}: runs at ${options.risk} risk because a file it watches changed (or the changes are unknown)`);
      }
    }
  } catch (error) {
    console.error(`${title}: ${error.message}`);
    return 2;
  }
  if (gates.length === 0) {
    console.error(`${title}: no gate selected`);
    return 2;
  }
  const poolSizes = { native: options.jobsNative, browser: options.jobsBrowser, cpp: options.jobsCpp, timing: options.jobsTiming };
  const logDir = join(root, "target", "checks");
  const durationsFile = join(logDir, "durations.json");
  const durations = readDurations(durationsFile);

  const rustLine = rustSkipped.size > 0 ? `SKIP ${rustSkipped.size} Rust gates (${[...rustSkipped].join(", ")}): ${rustReason}` : rustReason ? `Rust gates run: ${rustReason}` : "";
  const runnable = gates.filter((gate) => !rustSkipped.has(gate.name));

  if (options.list) {
    for (const gate of runnable) {
      const extra = [gate.needs.length ? `needs ${gate.needs.join(",")}` : "", gate.uses.length ? `uses ${gate.uses.join(",")}` : ""].filter(Boolean).join("; ");
      print(`${gate.pool.padEnd(7)} ${gate.name.padEnd(34)} ${commandFor(gate, options).join(" ")}${extra ? `  (${extra})` : ""}`);
    }
    print(`${runnable.length} gates; lanes: native ${poolSizes.native}, browser ${poolSizes.browser}, cpp ${poolSizes.cpp}, timing ${poolSizes.timing}`);
    if (rustLine) print(rustLine);
    for (const { name, reason } of coveredGates(runnable)) print(`skip ${name}: ${reason}`);
    printTimingDecisions(evaluateConditions(runnable, root, options), options, print);
    return 0;
  }

  // Before anything builds: a folder over the size limit is cleaned (target_size.mjs).
  pruneTarget(root, print);
  pruneCppBuilds(root, print);
  mkdirSync(logDir, { recursive: true });
  for (const file of readdirSync(logDir)) if (file.endsWith(".log")) unlinkSync(join(logDir, file));
  // Any finished-task check (every risk) starts from no old pictures, so the ones left are this run's.
  const fullRun = !options.fast && !options.only && options.skip.length === 0;
  if (fullRun && pictureFolders.length > 0) print(`removed ${removePictures(root, pictureFolders)} old pictures`);

  const states = new Map(gates.map((gate) => [gate.name, "pending"]));
  const results = new Map();
  if (rustLine) print(rustLine);
  for (const name of rustSkipped) {
    states.set(name, "skipped");
    results.set(name, { status: "skipped", seconds: 0, note: rustReason });
  }
  const conditions = evaluateConditions(runnable, root, options);
  printTimingDecisions(conditions, options, print);
  for (const { name, reason } of coveredGates(runnable)) {
    states.set(name, "skipped");
    results.set(name, { status: "skipped", seconds: 0, note: reason });
    print(`SKIP ${name}: ${reason}`);
  }
  for (const [name, condition] of conditions) {
    if (condition.run) continue;
    if (!condition.error) {
      states.set(name, "skipped");
      results.set(name, { status: "skipped", seconds: 0, note: condition.reason });
    } else {
      states.set(name, "failed");
      results.set(name, { status: "failed", seconds: 0, note: condition.error });
    }
  }
  print(`${runnable.length} gates; lanes: native ${poolSizes.native} at once, browser ${poolSizes.browser}, timing ${poolSizes.timing} at once after the rest at normal priority, the rest below normal; logs in ${logDir}`);

  const started = Date.now();
  const running = new Map();
  process.on("exit", () => running.forEach((entry) => entry.child && killTree(entry.child)));
  for (const signal of ["SIGINT", "SIGTERM", "SIGHUP", "SIGBREAK"]) process.on(signal, () => process.exit(1));

  const startGate = async (gate) => {
    states.set(gate.name, "running");
    const entry = { child: null, startedAt: Date.now() };
    running.set(gate.name, entry);
    const logPath = join(logDir, logFileName(gate.name));
    const [command, ...args] = commandFor(gate, options);
    const log = createWriteStream(logPath);
    log.write(`$ ${[command, ...args].join(" ")}\n`);
    const env = { ...process.env, ...gate.env };
    return new Promise((resolve) => {
      let timedOut = false;
      const child = spawn(resolveCommand(command), args, { cwd: root, env, windowsHide: true });
      entry.child = child;
      applyGatePriority(child.pid, gate.pool, print);
      child.stdout.pipe(log, { end: false });
      child.stderr.pipe(log, { end: false });
      const timer = setTimeout(() => {
        timedOut = true;
        killTree(child);
      }, gate.timeoutSeconds * 1000);
      const finish = (code, spawnError, signal = null) => {
        clearTimeout(timer);
        const seconds = Math.round((Date.now() - entry.startedAt) / 1000);
        log.end(() => {
          if (code === 0 && !timedOut) resolve({ status: "passed", seconds });
          else {
            const why = spawnError ? `could not start ${command}: ${spawnError.message}` : timedOut ? `timed out after ${gate.timeoutSeconds} s` : failureNote(code, signal, failureHint(logPath));
            resolve({ status: "failed", seconds, note: why, log: logPath });
          }
        });
      };
      child.on("error", (error) => finish(1, error));
      child.on("exit", (code, signal) => finish(code, undefined, signal));
    });
  };

  await new Promise((allDone) => {
    const heartbeat = setInterval(() => {
      const pending = [...states.values()].filter((state) => state === "pending").length;
      print(`running ${[...running.keys()].join(", ")} (${pending} waiting, ${formatSeconds(Math.round((Date.now() - started) / 1000))} so far)`);
    }, HEARTBEAT_MS);
    const advance = () => {
      for (;;) {
        const blocked = blockedGates(gates, states, options);
        if (blocked.length === 0) break;
        for (const { name, reason } of blocked) {
          states.set(name, "skipped");
          results.set(name, { status: "skipped", seconds: 0, note: reason });
          print(`SKIP ${name}: ${reason}`);
        }
      }
      for (const gate of gatesToStart(gates, states, poolSizes, durations, { keepGoing: options.keepGoing })) {
        startGate(gate).then((result) => {
          running.delete(gate.name);
          states.set(gate.name, result.status);
          results.set(gate.name, result);
          if (result.status === "passed") print(`PASS ${gate.name} ${formatSeconds(result.seconds)}`);
          else print(`FAIL ${gate.name} ${formatSeconds(result.seconds)}: ${result.note}${result.log ? ` (log ${result.log})` : ""}`);
          advance();
        });
      }
      if (![...states.values()].some((state) => state === "pending" || state === "running")) {
        clearInterval(heartbeat);
        allDone();
      }
    };
    advance();
  });

  const wall = Math.round((Date.now() - started) / 1000);
  for (const gate of gates) {
    const result = results.get(gate.name);
    if (result?.status === "passed") durations[gate.name] = result.seconds;
  }
  writeFileSync(durationsFile, `${JSON.stringify(durations, null, 2)}\n`);

  const lines = [];
  const failed = gates.filter((gate) => results.get(gate.name)?.status === "failed");
  const skipped = gates.filter((gate) => results.get(gate.name)?.status === "skipped");
  const passed = gates.filter((gate) => results.get(gate.name)?.status === "passed");
  const gateSeconds = passed.concat(failed).reduce((sum, gate) => sum + results.get(gate.name).seconds, 0);
  lines.push(`summary (${options.fast ? "fast" : !fullRun ? "partial" : options.risk === "high" ? "full" : `${options.risk}-risk`} run, ${new Date().toISOString()})`);
  for (const pool of POOLS) {
    const inPool = runnable.filter((gate) => gate.pool === pool);
    if (inPool.length === 0) continue;
    lines.push(`  ${pool}:`);
    for (const gate of inPool) {
      const result = results.get(gate.name);
      lines.push(`    ${result.status.toUpperCase().padEnd(7)} ${String(result.seconds).padStart(5)} s  ${gate.name}${result.note && result.status !== "passed" ? `  (${result.note})` : ""}`);
    }
  }
  if (rustLine) lines.push(rustLine);
  lines.push(`${passed.length} passed, ${failed.length} failed, ${skipped.length} skipped; wall time ${formatSeconds(wall)} (gates one after another would take ${formatSeconds(gateSeconds)})`);
  if (pictureFolders.length > 0) lines.push(`pictures (open them): ${countPictures(root, pictureFolders).join(", ")}`);
  for (const gate of failed) {
    const result = results.get(gate.name);
    lines.push(`FAILED ${gate.name}: ${result.note}${result.log ? ` (log ${result.log})` : ""}`);
  }
  writeFileSync(join(logDir, "summary.txt"), `${lines.join("\n")}\n`);
  lines.forEach(print);
  return failed.length === 0 ? 0 : 1;
}
