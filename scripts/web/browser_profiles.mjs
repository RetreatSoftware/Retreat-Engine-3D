// The throwaway browser profiles of `run_in_browser.mjs`: one fresh `--user-data-dir` per run, deleted
// when the run ends.
//
// Why: every run used to leave its profile (0.1-0.6 GB of SwiftShader shader cache and Chrome data)
// in the temp folder; 1840 runs between 2026-11-18 and 2026-11-29 left 84 GB on the PC. Now a run
// deletes its own profile on every way out (`removeBrowserProfile`, called by `endBrowser`), and each
// new run also deletes profiles older than `STALE_PROFILE_AGE_MS` that a killed run could not delete
// (`removeStaleBrowserProfiles`). No run lasts that long, so a profile in use is never touched.

import { mkdtempSync, readdirSync, rmSync, statSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

/** Every profile folder is `<temp>/retreat-browser-<random>` (`mkdtempSync` adds six characters). */
export const PROFILE_PREFIX = "retreat-browser-";
/** A profile older than this belongs to a run that was killed; runs end within their `--timeout`. */
export const STALE_PROFILE_AGE_MS = 24 * 60 * 60 * 1000;
// Chrome's processes keep files open for a moment after a tree kill on Windows, so the first delete
// fails with EPERM or EBUSY. Node 24's `rmSync` throws at once then, whatever `maxRetries` says
// (measured 2026-11-29), so the retries are our own: every `REMOVE_RETRY_DELAY_MS` until
// `REMOVE_DEADLINE_MS` has passed.
const REMOVE_DEADLINE_MS = 15_000;
const REMOVE_RETRY_DELAY_MS = 100;
const RETRIED_ERRORS = new Set(["EPERM", "EBUSY", "ENOTEMPTY", "EACCES"]);

/** Waits without returning to the event loop (works in an `exit` handler). */
function sleepSync(ms) {
  Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);
}

/**
 * The folder of the old browser slots (the one-browser limit, removed 2026-12-08) shares the prefix;
 * it is not a profile, so the sweep leaves it alone.
 */
const KEPT_FOLDERS = new Set(["retreat-browser-slots"]);

/** Makes a new empty profile folder and returns its path. */
export function createBrowserProfile(parent = tmpdir()) {
  return mkdtempSync(join(parent, PROFILE_PREFIX));
}

/** Deletes a profile folder. Synchronous, so it also works in an `exit` handler. Never throws. */
export function removeBrowserProfile(profile, deadlineMs = REMOVE_DEADLINE_MS) {
  if (!profile) return true;
  const giveUpAt = Date.now() + deadlineMs;
  for (;;) {
    try {
      rmSync(profile, { recursive: true, force: true });
      return true;
    } catch (error) {
      if (RETRIED_ERRORS.has(error.code) && Date.now() < giveUpAt) {
        sleepSync(REMOVE_RETRY_DELAY_MS);
        continue;
      }
      console.error(
        `run_in_browser: could not delete the browser profile ${profile} (${error.message}); ` +
          `a later run deletes it once it is older than ${STALE_PROFILE_AGE_MS / 3_600_000} h`,
      );
      return false;
    }
  }
}

/**
 * Which entries of the temp folder are stale profiles (pure, tested): names with the profile prefix,
 * except the slot folder, last changed more than `maxAgeMs` before `now`.
 */
export function staleProfileNames(entries, now, maxAgeMs = STALE_PROFILE_AGE_MS) {
  return entries
    .filter(({ name }) => name.startsWith(PROFILE_PREFIX) && !KEPT_FOLDERS.has(name))
    .filter(({ modifiedMs }) => now - modifiedMs > maxAgeMs)
    .map(({ name }) => name)
    .sort();
}

/** Deletes the profiles killed runs left behind. Returns how many it deleted. */
export function removeStaleBrowserProfiles(parent = tmpdir(), now = Date.now(), maxAgeMs = STALE_PROFILE_AGE_MS) {
  const entries = [];
  for (const entry of readdirSync(parent, { withFileTypes: true })) {
    if (!entry.isDirectory() || !entry.name.startsWith(PROFILE_PREFIX)) continue;
    try {
      entries.push({ name: entry.name, modifiedMs: statSync(join(parent, entry.name)).mtimeMs });
    } catch {
      // Gone already (another run removed it).
    }
  }
  let removed = 0;
  for (const name of staleProfileNames(entries, now, maxAgeMs)) {
    if (removeBrowserProfile(join(parent, name))) removed += 1;
  }
  return removed;
}
