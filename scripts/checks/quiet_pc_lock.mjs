// The quiet-PC lock: one timing check (network check, full loop, load run, the engine's network
// scenarios) at a time on the whole PC, across every session and repository (the user's rule,
// 2026-12-08: timing checks need a quiet PC; they measure ticks, bytes and corrections in real time).
//
// The lock is one file, `holder.json`, in one folder for the whole PC (`quietPcFolder()`; the env
// variable `RETREAT_QUIET_PC_DIR` overrides it, for tests). Checking and taking happen under the
// folder's mutex (a `.mutex` directory: creating one is atomic), so two scripts never both take it.
// The holder names its process, what it runs and since when. A holder whose process has ended (a
// killed script) is stale and is taken over. A waiting script says who holds the lock, again every
// 30 s, and gives up after its timeout with a message that says what to do.
//
// Released on every way out: `release()` (pass or fail), the process's `exit` (an error, a signal,
// the runner ending a timed-out gate); a killed process leaves a stale holder that the next taker
// replaces. A child of the holder (a check started by the runner that holds the lock) passes
// through: the runner sets `RETREAT_QUIET_PC_HOLDER` to its pid for its children.
//
// Pure apart from the file system, the clock and the injected `isAlive`, so `quiet_pc_lock.test.mjs`
// checks it with a temporary folder (`node --test scripts/checks/`).

import { mkdirSync, readFileSync, rmdirSync, statSync, unlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

/** Environment variable a lock holder sets for its children, so a nested taker passes through. */
export const HOLDER_ENV = "RETREAT_QUIET_PC_HOLDER";
const POLL_MS = 500;
const REPORT_MS = 30_000;
/** A mutex older than this belongs to a script that died while holding it (holds take milliseconds). */
const STALE_MUTEX_MS = 5_000;

/** The folder of the lock: one for the whole PC. */
export function quietPcFolder() {
  return process.env.RETREAT_QUIET_PC_DIR ?? join(tmpdir(), "retreat-quiet-pc");
}

/** Whether process `pid` still runs (signal 0 tests without signalling). */
export function processIsAlive(pid) {
  if (!Number.isInteger(pid) || pid <= 0) return false;
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return error.code === "EPERM";
  }
}

function holderFile(folder) {
  return join(folder, "holder.json");
}

/** The holder written in the lock file, or `null` when there is none (or it cannot be read). */
export function readHolder(folder) {
  try {
    return JSON.parse(readFileSync(holderFile(folder), "utf8"));
  } catch {
    return null;
  }
}

/** Runs `work` while holding the folder's mutex, so checking and taking never interleave. */
function withMutex(folder, work) {
  const mutex = join(folder, ".mutex");
  const sleeper = new Int32Array(new SharedArrayBuffer(4));
  for (let attempt = 0; ; attempt += 1) {
    try {
      mkdirSync(mutex);
      break;
    } catch (error) {
      if (error.code !== "EEXIST") throw error;
      try {
        if (Date.now() - statSync(mutex).mtimeMs > STALE_MUTEX_MS) rmdirSync(mutex);
      } catch {}
      if (attempt > 2000) throw new Error(`quiet-PC lock: the mutex ${mutex} stays taken; remove it if no Retreat check runs`);
      Atomics.wait(sleeper, 0, 0, 5);
    }
  }
  try {
    return work();
  } finally {
    try {
      rmdirSync(mutex);
    } catch {}
  }
}

/**
 * Takes the lock if it is free or its holder's process has ended. Returns `true` when taken (the
 * holder file now names `holder`), `false` when another live process holds it.
 */
export function tryTakeQuietPc({ folder = quietPcFolder(), holder, isAlive = processIsAlive }) {
  mkdirSync(folder, { recursive: true });
  return withMutex(folder, () => {
    const current = readHolder(folder);
    if (current && current.pid !== holder.pid && isAlive(current.pid)) return false;
    writeFileSync(holderFile(folder), JSON.stringify(holder));
    return true;
  });
}

/** Frees the lock if `pid` holds it (safe to call twice, and when the lock was taken over). */
export function releaseQuietPc({ folder = quietPcFolder(), pid }) {
  try {
    withMutex(folder, () => {
      const current = readHolder(folder);
      if (current && current.pid === pid) unlinkSync(holderFile(folder));
    });
  } catch {}
}

/** One line naming who holds the lock, for the waiting message. */
export function describeHolder(holder, now = Date.now()) {
  if (!holder) return "nobody";
  const minutes = Math.round((now - Date.parse(holder.since)) / 60_000);
  return `${holder.label} (process ${holder.pid}, in ${holder.cwd}, for ${minutes} min)`;
}

/**
 * Takes the quiet-PC lock, waiting while another live process holds it (at most `timeoutMs`).
 * Returns `{ release() }`. Passes through (and releases nothing) when this process's parent
 * chain already holds it (`RETREAT_QUIET_PC_HOLDER` names the live holder). Throws, with what to
 * do, when the lock does not free in time.
 */
export async function acquireQuietPc({
  label,
  timeoutMs,
  folder = quietPcFolder(),
  isAlive = processIsAlive,
  log = (line) => console.log(line),
  pid = process.pid,
  pollMs = POLL_MS,
  reportMs = REPORT_MS,
}) {
  const inherited = Number(process.env[HOLDER_ENV]);
  const current = readHolder(folder);
  if (Number.isInteger(inherited) && current && current.pid === inherited && isAlive(inherited)) {
    return { release() {}, passedThrough: true };
  }
  const holder = { pid, label, cwd: process.cwd(), since: new Date().toISOString() };
  const deadline = Date.now() + timeoutMs;
  let reportedAt = 0;
  const started = Date.now();
  for (;;) {
    if (tryTakeQuietPc({ folder, holder, isAlive })) {
      if (reportedAt !== 0) log(`quiet-PC lock: taken for ${label} after waiting ${Math.round((Date.now() - started) / 1000)} s`);
      const release = () => releaseQuietPc({ folder, pid });
      process.once("exit", release);
      return {
        passedThrough: false,
        release() {
          process.removeListener("exit", release);
          release();
        },
      };
    }
    const now = Date.now();
    if (now >= deadline) {
      throw new Error(
        `quiet-PC lock: still held by ${describeHolder(readHolder(folder), now)} after ${Math.round(timeoutMs / 1000)} s; ` +
          `wait for that check to end and run again, or end that process if it is stuck (the lock file is ${holderFile(folder)})`,
      );
    }
    if (now - reportedAt >= reportMs) {
      log(`quiet-PC lock: ${label} waits; held by ${describeHolder(readHolder(folder), now)}`);
      reportedAt = now;
    }
    await new Promise((resolve) => setTimeout(resolve, pollMs));
  }
}
