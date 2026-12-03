// At most MAX_BROWSERS browsers (Chrome, Chromium, Edge; headless or not) started by Retreat scripts
// at once on this PC (the user's rule, 2026-12-03: 5; it was 2 since six headless
// Chrome instances with the software renderer froze the PC). Every script that starts a browser takes a slot first:
// `run_in_browser.mjs` itself, and `with_browser_slot.mjs` around any other command that starts
// one (the wasm-bindgen test runner).
//
// A slot is a file `slot-<n>.json` in one folder for the whole PC (`slotFolder()`); every check and
// change of the slots happens under the folder's mutex (a `.mutex` directory), so two scripts never
// take the same slot. It names the script's process
// (`runner`) and, once started, its browser's (`browser`). A slot whose runner and browser have
// both ended is stale (a killed script) and is taken over; while either still runs it is held. A
// script that finds every slot held waits, says so with the holders, and gives up after its
// timeout with a message that says what to do.
//
// Pure apart from the file system and the injected `isAlive`, so `browser_slots.test.mjs` checks it
// with a temporary folder (`node --test scripts/web/browser_slots.test.mjs`).

import { existsSync, mkdirSync, readFileSync, rmdirSync, statSync, unlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

/** Browsers Retreat scripts may have open at once on this PC (the user's rule). */
export const MAX_BROWSERS = 5;
/** How often a waiting script looks for a free slot. */
const POLL_MS = 500;
/** How often a waiting script repeats who holds the slots. */
const REPORT_MS = 30_000;
/** A slot file still empty after this long belongs to a script that died while creating it. */
const EMPTY_SLOT_GRACE_MS = 10_000;

/** The folder of the slot files: one for the whole PC (`RETREAT_BROWSER_SLOTS` overrides it). */
export function slotFolder() {
  return process.env.RETREAT_BROWSER_SLOTS ?? join(tmpdir(), "retreat-browser-slots");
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

/** The holder written in a slot file, `null` while it is still being written. */
function readHolder(file) {
  try {
    const text = readFileSync(file, "utf8");
    return text.trim() === "" ? null : JSON.parse(text);
  } catch {
    return null;
  }
}

/** Whether the slot file `file` is held: its runner or its browser still runs. */
function isHeld(file, isAlive, now) {
  const holder = readHolder(file);
  if (holder === null) {
    try {
      return now - statSync(file).mtimeMs < EMPTY_SLOT_GRACE_MS;
    } catch {
      return false;
    }
  }
  return isAlive(holder.runner) || isAlive(holder.browser);
}

/** A mutex older than this belongs to a script that died while holding it (holds take milliseconds). */
const STALE_MUTEX_MS = 5_000;

/**
 * Runs `work` while holding the folder's mutex (a directory: creating one is atomic), so checking
 * and taking slots never interleaves between scripts (two scripts taking over one stale slot).
 */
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
      if (attempt > 2000) throw new Error(`browser slots: the mutex ${mutex} stays taken; remove it if no Retreat script runs`);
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

/** Tries every slot once; returns the file taken, or `null` when all are held. */
export function tryTakeSlot({ folder, limit, holder, isAlive = processIsAlive, now = Date.now() }) {
  mkdirSync(folder, { recursive: true });
  return withMutex(folder, () => {
    for (let index = 0; index < limit; index += 1) {
      const file = join(folder, `slot-${index}.json`);
      // A slot is free when there is no file, or its runner and browser have both ended (stale).
      if (existsSync(file) && isHeld(file, isAlive, now)) continue;
      writeFileSync(file, JSON.stringify(holder));
      return file;
    }
    return null;
  });
}

/** Who holds the slots, for the waiting message. */
export function describeHolders({ folder, limit }) {
  const lines = [];
  for (let index = 0; index < limit; index += 1) {
    const holder = readHolder(join(folder, `slot-${index}.json`));
    if (holder) lines.push(`slot ${index}: ${holder.script} (process ${holder.runner}, browser ${holder.browser ?? "starting"})`);
  }
  return lines.join("; ");
}

/**
 * Takes a browser slot, waiting while every slot is held (at most `timeoutMs`). Returns the slot:
 * `setBrowser(pid)` records the browser once it is started, `release()` frees the slot (also
 * safe twice). Throws, with what to do, when no slot frees in time.
 */
export async function acquireBrowserSlot({
  script,
  limit = MAX_BROWSERS,
  folder = slotFolder(),
  timeoutMs,
  isAlive = processIsAlive,
  log = (line) => console.log(line),
}) {
  const holder = { runner: process.pid, browser: null, script, since: new Date().toISOString() };
  const deadline = Date.now() + timeoutMs;
  let reportedAt = 0;
  for (;;) {
    const file = tryTakeSlot({ folder, limit, holder, isAlive });
    if (file) {
      let released = false;
      return {
        file,
        setBrowser(pid) {
          holder.browser = pid;
          if (!released) withMutex(folder, () => writeFileSync(file, JSON.stringify(holder)));
        },
        release() {
          if (released) return;
          released = true;
          try {
            withMutex(folder, () => {
              if (readHolder(file)?.runner === holder.runner) unlinkSync(file);
            });
          } catch {}
        },
      };
    }
    if (Date.now() >= deadline) {
      throw new Error(
        `no browser slot freed within ${Math.round(timeoutMs / 1000)} s: at most ${limit} browsers may run at once on ` +
          `this PC and they are held by ${describeHolders({ folder, limit })}; wait for those runs or end them ` +
          `(slot files in ${folder})`,
      );
    }
    if (Date.now() - reportedAt >= REPORT_MS) {
      reportedAt = Date.now();
      log(
        `browser slots: waiting for a free slot (at most ${limit} browsers at once on this PC); held by ` +
          `${describeHolders({ folder, limit })}`,
      );
    }
    await new Promise((wait) => setTimeout(wait, POLL_MS));
  }
}
