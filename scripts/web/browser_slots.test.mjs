// Tests of the machine-wide browser limit (`browser_slots.mjs`):
//   node --test scripts/web/browser_slots.test.mjs
// Each test uses its own temporary slot folder and decides which process ids "still run".

import assert from "node:assert/strict";
import { mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";

import { MAX_BROWSERS, acquireBrowserSlot, tryTakeSlot } from "./browser_slots.mjs";

const folder = () => mkdtempSync(join(tmpdir(), "retreat-slots-test-"));
const holder = (runner, browser = null) => ({ runner, browser, script: `script-${runner}`, since: "now" });

test("the user's limit is five browsers", () => {
  assert.equal(MAX_BROWSERS, 5);
});

test("two slots are taken, a third script finds none until one is freed", async () => {
  const dir = folder();
  const running = new Set([101, 102, 103]);
  const isAlive = (pid) => running.has(pid);
  assert.ok(tryTakeSlot({ folder: dir, limit: 2, holder: holder(101), isAlive }));
  assert.ok(tryTakeSlot({ folder: dir, limit: 2, holder: holder(102), isAlive }));
  assert.equal(tryTakeSlot({ folder: dir, limit: 2, holder: holder(103), isAlive }), null);
  // The waiting script gives up after its timeout and names the holders.
  await assert.rejects(
    acquireBrowserSlot({ script: "third", limit: 2, folder: dir, timeoutMs: 600, isAlive, log: () => {} }),
    /at most 2 browsers.*script-101.*script-102/,
  );
});

test("a waiting script gets the slot its holder frees", async () => {
  const dir = folder();
  const first = await acquireBrowserSlot({ script: "first", limit: 1, folder: dir, timeoutMs: 1000, log: () => {} });
  const waiting = acquireBrowserSlot({ script: "second", limit: 1, folder: dir, timeoutMs: 5000, log: () => {} });
  setTimeout(() => first.release(), 200);
  const second = await waiting;
  assert.equal(second.file, first.file);
  second.release();
  first.release(); // A second release does nothing (and never frees another script's slot).
  assert.ok(tryTakeSlot({ folder: dir, limit: 1, holder: holder(process.pid) }));
});

test("a slot whose script and browser have ended is taken over", () => {
  const dir = folder();
  writeFileSync(join(dir, "slot-0.json"), JSON.stringify(holder(201, 202)));
  const file = tryTakeSlot({ folder: dir, limit: 1, holder: holder(301), isAlive: () => false });
  assert.equal(file, join(dir, "slot-0.json"));
  assert.equal(JSON.parse(readFileSync(file, "utf8")).runner, 301);
});

test("a slot stays held while its browser runs, even when its script was killed", () => {
  const dir = folder();
  writeFileSync(join(dir, "slot-0.json"), JSON.stringify(holder(201, 202)));
  const isAlive = (pid) => pid === 202;
  assert.equal(tryTakeSlot({ folder: dir, limit: 1, holder: holder(301), isAlive }), null);
});

test("the browser's process is recorded in the slot", async () => {
  const dir = folder();
  const slot = await acquireBrowserSlot({ script: "one", limit: 2, folder: dir, timeoutMs: 1000, log: () => {} });
  slot.setBrowser(4242);
  assert.equal(JSON.parse(readFileSync(slot.file, "utf8")).browser, 4242);
  slot.release();
});

test("more scripts than slots, started at once, never hold more than MAX_BROWSERS", async () => {
  const dir = folder();
  const module = new URL("./browser_slots.mjs", import.meta.url).href;
  // Each child takes a slot, holds it 300 ms, and prints when it held it.
  const child = `
    const { acquireBrowserSlot } = await import(${JSON.stringify(module)});
    const slot = await acquireBrowserSlot({ script: "race", folder: ${JSON.stringify(dir)}, timeoutMs: 20000, log: () => {} });
    const from = Date.now();
    await new Promise((wait) => setTimeout(wait, 300));
    const to = Date.now();
    slot.release();
    console.log(JSON.stringify({ from, to }));
  `;
  const { spawn } = await import("node:child_process");
  const runs = await Promise.all(
    Array.from({ length: MAX_BROWSERS + 4 }, () =>
      new Promise((resolveRun, rejectRun) => {
        const node = spawn(process.execPath, ["--input-type=module", "-e", child]);
        let output = "";
        node.stdout.on("data", (chunk) => (output += chunk));
        node.stderr.on("data", (chunk) => (output += chunk));
        node.on("exit", (code) => (code === 0 ? resolveRun(JSON.parse(output)) : rejectRun(new Error(output))));
      }),
    ),
  );
  const most = Math.max(...runs.map((run) => runs.filter((other) => other.from < run.to && run.from < other.to).length));
  assert.ok(most <= MAX_BROWSERS, `${most} scripts held a slot at the same time`);
  assert.equal(runs.length, MAX_BROWSERS + 4, "every script got a slot in the end");
});
