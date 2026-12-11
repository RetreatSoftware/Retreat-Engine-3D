import { test } from "node:test";
import assert from "node:assert/strict";
import { mkdtempSync, mkdirSync, writeFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { tmpdir } from "node:os";
import { folderBytes, mustClean, TARGET_LIMIT_BYTES } from "./target_size.mjs";

test("a folder's size counts every file below it", () => {
  const dir = mkdtempSync(join(tmpdir(), "retreat-target-size-"));
  try {
    mkdirSync(join(dir, "debug", "deps"), { recursive: true });
    writeFileSync(join(dir, "a.bin"), Buffer.alloc(100));
    writeFileSync(join(dir, "debug", "deps", "b.rlib"), Buffer.alloc(250));
    assert.equal(folderBytes(dir), 350);
    assert.equal(folderBytes(join(dir, "missing")), 0);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test("only a folder over the limit is cleaned", () => {
  assert.equal(mustClean(TARGET_LIMIT_BYTES), false);
  assert.equal(mustClean(TARGET_LIMIT_BYTES + 1), true);
  assert.equal(mustClean(10, 5), true);
});
