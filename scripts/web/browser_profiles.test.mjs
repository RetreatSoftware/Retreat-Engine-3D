// Tests of the throwaway browser profiles (`browser_profiles.mjs`):
//   node --test scripts/web/browser_profiles.test.mjs
// Each test uses its own temporary parent folder, never the real temp folder.

import assert from "node:assert/strict";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, utimesSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";

import {
  PROFILE_PREFIX,
  STALE_PROFILE_AGE_MS,
  createBrowserProfile,
  removeBrowserProfile,
  removeStaleBrowserProfiles,
  staleProfileNames,
} from "./browser_profiles.mjs";

const parentFolder = () => mkdtempSync(join(tmpdir(), "retreat-profiles-test-"));
const HOUR = 60 * 60 * 1000;

test("a profile is created under the parent and removed with everything in it", () => {
  const parent = parentFolder();
  const profile = createBrowserProfile(parent);
  assert.ok(profile.startsWith(join(parent, PROFILE_PREFIX)));
  mkdirSync(join(profile, "Default", "GPUCache"), { recursive: true });
  writeFileSync(join(profile, "Default", "GPUCache", "data_1"), "x".repeat(4096));
  assert.equal(removeBrowserProfile(profile), true);
  assert.equal(existsSync(profile), false);
  assert.deepEqual(readdirSync(parent), []);
});

test("removing no profile or one already gone is fine", () => {
  assert.equal(removeBrowserProfile(null), true);
  assert.equal(removeBrowserProfile(join(parentFolder(), `${PROFILE_PREFIX}gone00`)), true);
});

test("only old profiles count as stale, never the slot folder or other folders", () => {
  const now = 100 * HOUR;
  const old = now - STALE_PROFILE_AGE_MS - 1;
  const entries = [
    { name: `${PROFILE_PREFIX}bbbbbb`, modifiedMs: old },
    { name: `${PROFILE_PREFIX}aaaaaa`, modifiedMs: old },
    { name: `${PROFILE_PREFIX}fresh1`, modifiedMs: now - HOUR },
    { name: "retreat-browser-slots", modifiedMs: old },
    { name: "scoped_dir123", modifiedMs: old },
  ];
  assert.deepEqual(staleProfileNames(entries, now), [`${PROFILE_PREFIX}aaaaaa`, `${PROFILE_PREFIX}bbbbbb`]);
});

test("the sweep deletes profiles killed runs left and keeps a running one and the slots", () => {
  const parent = parentFolder();
  const leftOver = createBrowserProfile(parent);
  writeFileSync(join(leftOver, "Local State"), "{}");
  const running = createBrowserProfile(parent);
  const slots = join(parent, "retreat-browser-slots");
  mkdirSync(slots);
  const twoDaysAgo = new Date(Date.now() - 2 * STALE_PROFILE_AGE_MS);
  utimesSync(leftOver, twoDaysAgo, twoDaysAgo);
  utimesSync(slots, twoDaysAgo, twoDaysAgo);

  assert.equal(removeStaleBrowserProfiles(parent), 1);
  assert.equal(existsSync(leftOver), false);
  assert.equal(existsSync(running), true);
  assert.equal(existsSync(slots), true);
});
