import assert from "node:assert/strict";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";

import { firstFailingPrefix } from "./bisect_prefix.mjs";
import { enqueue, isFinal, listPending, liveRunnerPid, newSubmissionId, readResult, releaseRunner, removePending, takeRunner, writeResult } from "./check_queue.mjs";

const temp = () => mkdtempSync(join(tmpdir(), "retreat-queue-test-"));

test("bisection finds the first failing prefix, whichever submission is the culprit", async () => {
  for (const count of [1, 2, 3, 5, 8]) {
    for (let culprit = 1; culprit <= count; culprit += 1) {
      const asked = [];
      const found = await firstFailingPrefix(count, async (prefix) => {
        asked.push(prefix);
        return prefix >= culprit;
      });
      assert.equal(found, culprit, `count ${count}, culprit ${culprit}`);
      assert.ok(asked.length <= Math.ceil(Math.log2(count)) + 1, `asked ${asked.length} times for ${count}`);
    }
  }
  await assert.rejects(() => firstFailingPrefix(0, async () => true), /count must be 1 or more/);
});

test("submissions are listed oldest first and leave the list when removed", () => {
  const folder = temp();
  try {
    const first = newSubmissionId(1000);
    const second = newSubmissionId(2000);
    enqueue({ id: second, repoPath: "r", originUrl: "o", commit: "c2", label: "b" }, folder);
    enqueue({ id: first, repoPath: "r", originUrl: "o", commit: "c1", label: "a" }, folder);
    assert.deepEqual(listPending(folder).map((entry) => entry.label), ["a", "b"]);
    assert.equal(readResult(first, folder).status, "waiting");
    removePending(first, folder);
    assert.deepEqual(listPending(folder).map((entry) => entry.label), ["b"]);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

test("only pass and fail are final results", () => {
  assert.equal(isFinal({ status: "pass" }), true);
  assert.equal(isFinal({ status: "fail" }), true);
  for (const status of ["waiting", "running"]) assert.equal(isFinal({ status }), false);
  assert.equal(isFinal(null), false);
  const folder = temp();
  try {
    writeResult({ id: "x", status: "pass", note: "n" }, folder);
    assert.equal(readResult("x", folder).note, "n");
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

test("one runner at a time: a live holder keeps the role, a dead one is replaced", () => {
  const folder = temp();
  try {
    const alive = new Set([111]);
    const isAlive = (pid) => alive.has(pid);
    assert.equal(takeRunner(folder, 111, isAlive), true);
    assert.equal(liveRunnerPid(folder, isAlive), 111);
    assert.equal(takeRunner(folder, 222, isAlive), false, "a live runner is not replaced");
    alive.delete(111);
    assert.equal(liveRunnerPid(folder, isAlive), null);
    assert.equal(takeRunner(folder, 222, isAlive), true, "a dead runner is replaced");
    releaseRunner(folder, 111); // not the holder: changes nothing
    assert.equal(takeRunner(folder, 333, (pid) => pid === 222), false);
    releaseRunner(folder, 222);
    assert.equal(takeRunner(folder, 333, isAlive), true);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

test("a git failure never has an empty message", async () => {
  const { describeFailure } = await import("./queue_git.mjs");
  assert.match(describeFailure({ status: 1, stderr: "fatal: bad\n" }), /fatal: bad/);
  assert.match(describeFailure({ status: null, error: new Error("spawn EAGAIN") }), /could not run git: spawn EAGAIN/);
  assert.match(describeFailure({ status: null, signal: "SIGKILL" }), /ended by signal SIGKILL/);
  assert.match(describeFailure({ status: 3, stderr: "" }), /status 3 and no message/);
});
