// node --test scripts/web/kill_stragglers.test.mjs
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { basename } from "node:path";
import { test } from "node:test";

import { killProcessesNaming } from "./kill_stragglers.mjs";

test("kills the processes whose command line names the marker, and no other", { skip: process.platform !== "win32" }, async () => {
  const marker = `retreat-straggler-${process.pid}`;
  const sleeper = (tag) => spawn(process.execPath, ["-e", "setInterval(() => {}, 1000)", tag], { stdio: "ignore", windowsHide: true });
  const named = sleeper(marker);
  const other = sleeper("unrelated");
  const exited = new Promise((done) => named.once("exit", done));
  try {
    await Promise.all([named, other].map((child) => new Promise((done) => child.once("spawn", done))));
    assert.equal(killProcessesNaming(marker, basename(process.execPath)), 1);
    await exited;
    assert.equal(other.exitCode, null);
  } finally {
    named.kill();
    other.kill();
  }
});
