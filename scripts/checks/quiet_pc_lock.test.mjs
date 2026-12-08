// node --test scripts/checks/
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";

import { acquireQuietPc, describeHolder, readHolder, releaseQuietPc, tryTakeQuietPc } from "./quiet_pc_lock.mjs";

const HERE = dirname(fileURLToPath(import.meta.url));

function withFolder(work) {
  const folder = mkdtempSync(join(tmpdir(), "retreat-quiet-pc-test-"));
  return Promise.resolve(work(folder)).finally(() => rmSync(folder, { recursive: true, force: true }));
}

const holder = (pid, label = `check ${pid}`) => ({ pid, label, cwd: "repo", since: new Date().toISOString() });

test("one holder at a time; a live holder keeps it, release frees it", () =>
  withFolder((folder) => {
    const alive = new Set([10, 20]);
    const isAlive = (pid) => alive.has(pid);
    assert.equal(tryTakeQuietPc({ folder, holder: holder(10), isAlive }), true);
    assert.equal(tryTakeQuietPc({ folder, holder: holder(20), isAlive }), false);
    assert.equal(readHolder(folder).pid, 10);
    releaseQuietPc({ folder, pid: 20 }); // not the holder: nothing changes
    assert.equal(readHolder(folder).pid, 10);
    releaseQuietPc({ folder, pid: 10 });
    assert.equal(readHolder(folder), null);
    assert.equal(tryTakeQuietPc({ folder, holder: holder(20), isAlive }), true);
  }));

test("a holder whose process ended is stale and is taken over", () =>
  withFolder((folder) => {
    assert.equal(tryTakeQuietPc({ folder, holder: holder(10), isAlive: () => true }), true);
    assert.equal(tryTakeQuietPc({ folder, holder: holder(20), isAlive: (pid) => pid === 20 }), true);
    assert.equal(readHolder(folder).pid, 20);
  }));

test("a waiting taker says who holds the lock and gives up after its timeout with what to do", () =>
  withFolder(async (folder) => {
    tryTakeQuietPc({ folder, holder: holder(10, "dc checks net:native"), isAlive: () => true });
    const lines = [];
    await assert.rejects(
      acquireQuietPc({ label: "engine net:boxes", timeoutMs: 300, folder, isAlive: () => true, log: (line) => lines.push(line), pid: 30, pollMs: 50 }),
      /still held by dc checks net:native \(process 10.*wait for that check to end/,
    );
    assert.match(lines[0], /engine net:boxes waits; held by dc checks net:native \(process 10, in repo/);
  }));

test("a waiting taker gets the lock as soon as the holder releases it", () =>
  withFolder(async (folder) => {
    tryTakeQuietPc({ folder, holder: holder(10), isAlive: () => true });
    setTimeout(() => releaseQuietPc({ folder, pid: 10 }), 200);
    const lock = await acquireQuietPc({ label: "second", timeoutMs: 5000, folder, isAlive: () => true, log: () => {}, pid: 30, pollMs: 20 });
    assert.equal(readHolder(folder).pid, 30);
    lock.release();
    assert.equal(readHolder(folder), null);
  }));

test("describeHolder names nobody for a free lock", () => {
  assert.equal(describeHolder(null), "nobody");
});

/** Runs with_quiet_pc.mjs around a Node one-liner that prints its start and end times. */
function runWrapped(folder, name, holdMs) {
  const script = `console.log("${name} start " + Date.now()); setTimeout(() => console.log("${name} end " + Date.now()), ${holdMs});`;
  const child = spawn(process.execPath, [join(HERE, "with_quiet_pc.mjs"), "--", "node", "-e", script], {
    env: { ...process.env, RETREAT_QUIET_PC_DIR: folder },
  });
  let output = "";
  child.stdout.on("data", (chunk) => (output += chunk));
  child.stderr.on("data", (chunk) => (output += chunk));
  return new Promise((resolve) => child.on("exit", (code) => resolve({ code, output })));
}

test("two timing checks started at once run one after the other (real processes)", () =>
  withFolder(async (folder) => {
    const [first, second] = await Promise.all([runWrapped(folder, "one", 1500), runWrapped(folder, "two", 1500)]);
    assert.equal(first.code, 0, first.output);
    assert.equal(second.code, 0, second.output);
    const times = (output, name) => [Number(/start (\d+)/.exec(output)?.[1]), Number(/end (\d+)/.exec(output)?.[1])].map((n) => n || NaN);
    const [oneStart, oneEnd] = times(first.output, "one");
    const [twoStart, twoEnd] = times(second.output, "two");
    // Whichever got the lock first ended before the other started.
    assert.ok(oneEnd <= twoStart || twoEnd <= oneStart, `overlap: one ${oneStart}-${oneEnd}, two ${twoStart}-${twoEnd}`);
    const waiter = oneEnd <= twoStart ? second.output : first.output;
    assert.match(waiter, /waits; held by node -e/);
    assert.equal(readHolder(folder), null, "both released the lock");
  }));
