import { test } from "node:test";
import assert from "node:assert/strict";
import { existsSync, mkdtempSync, mkdirSync, writeFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { tmpdir } from "node:os";
import { folderBytes, mustClean, pruneCppBuilds, pruneTarget, TARGET_LIMIT_BYTES } from "./target_size.mjs";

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

function builtRepository() {
  const root = mkdtempSync(join(tmpdir(), "retreat-cpp-size-"));
  for (const [folder, bytes] of [["native-debug", 100], ["web-dev", 100], ["vcpkg_installed", 300]]) {
    mkdirSync(join(root, "engine", "build", folder), { recursive: true });
    writeFileSync(join(root, "engine", "build", folder, "build.ninja"), Buffer.alloc(bytes));
  }
  return root;
}
const there = (root, folder) => existsSync(join(root, "engine", "build", folder));
const prune = (root, limit) => {
  const printed = [];
  pruneCppBuilds(root, (line) => printed.push(line), limit);
  return printed;
};

test("a C++ build folder over the limit loses its preset folders and keeps the dependencies", () => {
  const root = builtRepository();
  try {
    assert.deepEqual(prune(root, 500), []);
    assert.match(prune(root, 400)[0], /^engine\/build\/ is .* removing the preset folders$/);
    assert.deepEqual([there(root, "native-debug"), there(root, "web-dev"), there(root, "vcpkg_installed")], [false, false, true]);
    prune(root, 200); // the dependencies alone are over the limit
    assert.equal(there(root, ""), false);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test("a repository without Cargo.toml has no target/ to prune", () => {
  const root = mkdtempSync(join(tmpdir(), "retreat-no-cargo-"));
  try {
    mkdirSync(join(root, "target"), { recursive: true });
    writeFileSync(join(root, "target", "big.bin"), Buffer.alloc(100));
    const printed = [];
    assert.deepEqual(pruneTarget(root, (line) => printed.push(line), 5), { bytes: 0, cleaned: false });
    assert.deepEqual(printed, []);
    assert.ok(existsSync(join(root, "target", "big.bin")));
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});
