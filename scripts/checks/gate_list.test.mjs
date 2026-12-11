// node --test scripts/checks/
import assert from "node:assert/strict";
import { test } from "node:test";

import { DEFAULT_TIMEOUT_SECONDS, expandGateList, matchesWildcard } from "./gate_list.mjs";

const files = { "scripts/verify": ["a.cmds", "b_browser.cmds", "c.cmds", "notes.md", "network"] };
const listFiles = (dir) => files[dir] ?? [];

test("a single gate gets its defaults", () => {
  const [gate] = expandGateList([{ name: "fmt", pool: "tool", run: ["cargo", "fmt"] }], listFiles);
  assert.deepEqual(gate, {
    name: "fmt",
    pool: "tool",
    run: ["cargo", "fmt"],
    needs: [],
    uses: [],
    mode: "full",
    fastArgs: null,
    env: {},
    whenChanged: null,
    coveredBy: null,
    skipUnless: null,
    timeoutSeconds: DEFAULT_TIMEOUT_SECONDS,
    minRisk: null,
    lowWhenChanged: null,
  });
});

test("an each entry makes one gate per matching file, sorted, with {file} and {stem} filled in", () => {
  const gates = expandGateList(
    [
      { name: "build", pool: "cargo", run: ["cargo", "build"] },
      {
        each: { dir: "scripts/verify", suffix: ".cmds", exclude: ["*_browser.cmds"] },
        name: "verify:{stem}",
        pool: "native",
        needs: ["build"],
        run: ["app", "--commands", "{file}"],
        usesFor: { c: ["saves-folder"] },
      },
    ],
    listFiles,
  );
  assert.deepEqual(gates.map((gate) => gate.name), ["build", "verify:a", "verify:c"]);
  assert.deepEqual(gates[1].run, ["app", "--commands", "scripts/verify/a.cmds"]);
  assert.deepEqual(gates[1].uses, []);
  assert.deepEqual(gates[2].uses, ["saves-folder"]);
  assert.deepEqual(gates[2].needs, ["build"]);
});

test("wildcards match whole file names", () => {
  assert.equal(matchesWildcard("giant_rat_browser.cmds", "*_browser.cmds"), true);
  assert.equal(matchesWildcard("browser.cmds", "*_browser.cmds"), false);
  assert.equal(matchesWildcard("a.cmds", "a.cmds"), true);
});

test("mistakes are refused with a message that names the gate and the fix", () => {
  const refuses = (entries, pattern) => assert.throws(() => expandGateList(entries, listFiles), pattern);
  refuses([{ name: "x", pool: "tool", run: ["a"], need: ["y"] }], /unknown field "need"/);
  refuses([{ name: "x", pool: "gpu", run: ["a"] }], /gate "x": pool "gpu" must be one of/);
  refuses([{ name: "x y", pool: "tool", run: ["a"] }], /name "x y" must be letters/);
  refuses([{ name: "x", pool: "tool", run: [] }], /run must be a non-empty array/);
  refuses([{ name: "x", pool: "tool", run: ["a"] }, { name: "x", pool: "tool", run: ["b"] }], /used twice/);
  refuses([{ name: "x", pool: "tool", run: ["a"], needs: ["missing"] }], /needs "missing", which is not in the list/);
  refuses(
    [
      { name: "x", pool: "tool", run: ["a"], needs: ["y"] },
      { name: "y", pool: "tool", run: ["a"], needs: ["x"] },
    ],
    /cycle: x -> y -> x/,
  );
  refuses([{ name: "x", pool: "tool", run: ["cargo", "test", "--workspace"], fastArgs: ["--lib"] }], /fastArgs .* must be the last arguments/);
  refuses([{ name: "x", pool: "tool", run: ["a"], mode: "slow" }], /mode "slow"/);
  refuses([{ each: { dir: "scripts/verify", suffix: ".rs" }, name: "v:{stem}", pool: "native", run: ["a"] }], /no file in scripts\/verify ends with .rs/);
  refuses(
    [{ each: { dir: "scripts/verify", suffix: ".cmds" }, name: "v:{stem}", pool: "native", run: ["a"], usesFor: { zzz: ["r"] } }],
    /usesFor names "zzz"/,
  );
  refuses([{ name: "x", pool: "timing", run: ["a"], skipUnless: { run: ["b"] } }], /skipUnless needs run/);
  refuses([{ name: "x", pool: "native", run: ["a"], whenChanged: { paths: ["src/**"] } }], /only timing gates may be skipped/);
  refuses([{ name: "x", pool: "timing", run: ["a"], whenChanged: { paths: [] } }], /whenChanged needs paths/);
  refuses([{ name: "x", pool: "timing", run: ["a"], whenChanged: { paths: ["a"], exept: [] } }], /whenChanged needs paths/);
});
