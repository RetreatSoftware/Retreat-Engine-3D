// node --test scripts/checks/
import assert from "node:assert/strict";
import { test } from "node:test";

import { expandGateList } from "./gate_list.mjs";
import { blockedGates, commandFor, coveredGates, criticalPathSeconds, gatesToStart, selectGates } from "./lane_plan.mjs";

/** A gate list shaped like a repository's: tools, Cargo gates on two locks, verify, browser, timing. */
function sampleGates() {
  return expandGateList(
    [
      { name: "fmt", pool: "tool", mode: "both", run: ["cargo", "fmt"] },
      { name: "build", pool: "cargo", uses: ["target-debug"], run: ["cargo", "build"] },
      { name: "test", pool: "cargo", mode: "both", uses: ["target-debug"], run: ["cargo", "test", "--workspace"], fastArgs: ["--workspace"] },
      { name: "clippy", pool: "cargo", uses: ["target-debug"], run: ["cargo", "clippy"] },
      { name: "wasm32", pool: "cargo", uses: ["target-wasm"], run: ["cargo", "check"] },
      { name: "web_build", pool: "cargo", uses: ["target-web"], run: ["build_web"] },
      { name: "verify:a", pool: "native", needs: ["build"], run: ["app", "a"] },
      { name: "verify:b", pool: "native", needs: ["build"], run: ["app", "b"], uses: ["saves"] },
      { name: "verify:c", pool: "native", needs: ["build"], run: ["app", "c"], uses: ["saves"] },
      { name: "browser:a", pool: "browser", needs: ["web_build"], run: ["browser", "a"] },
      { name: "net:native", pool: "timing", needs: ["build"], run: ["net"] },
      { name: "net:browser", pool: "timing", needs: ["build", "web_build"], run: ["net", "--browser"] },
    ],
    () => [],
  );
}

const names = (gates) => gates.map((gate) => gate.name);
const statesOf = (gates, overrides = {}) => new Map(gates.map((gate) => [gate.name, overrides[gate.name] ?? "pending"]));
const POOLS = { native: 2, browser: 4, timing: 1 };

test("the full run selects every full gate; fast selects fmt, test and the named verify scripts with their needs", () => {
  const gates = sampleGates();
  assert.equal(selectGates(gates).length, gates.length);
  assert.deepEqual(names(selectGates(gates, { fast: true })), ["fmt", "test"]);
  assert.deepEqual(names(selectGates(gates, { fast: true, verify: ["verify:b"] })), ["fmt", "build", "test", "verify:b"]);
});

test("risk levels: low runs tools and Cargo gates, medium adds verify scripts, high runs everything", () => {
  const gates = sampleGates();
  assert.deepEqual(names(selectGates(gates, { risk: "low" })), ["fmt", "build", "test", "clippy", "wasm32", "web_build"]);
  assert.deepEqual(names(selectGates(gates, { risk: "medium" })), ["fmt", "build", "test", "clippy", "wasm32", "web_build", "verify:a", "verify:b", "verify:c"]);
  assert.deepEqual(names(selectGates(gates, { risk: "high" })), names(selectGates(gates)));
  assert.throws(() => selectGates(gates, { risk: "tiny" }), /risk "tiny" must be one of low, medium, high/);
});

test("only takes names and prefixes plus everything they need; skip removes", () => {
  const gates = sampleGates();
  assert.deepEqual(names(selectGates(gates, { only: ["browser:"] })), ["web_build", "browser:a"]);
  assert.deepEqual(names(selectGates(gates, { only: ["net:browser"] })), ["build", "web_build", "net:browser"]);
  assert.deepEqual(names(selectGates(gates, { skip: ["net:", "browser:a"] })), ["fmt", "build", "test", "clippy", "wasm32", "web_build", "verify:a", "verify:b", "verify:c"]);
  assert.throws(() => selectGates(gates, { only: ["nope"] }), /--only nope: no gate is called that/);
});

test("at the start: one gate per Cargo lock, the longest path first, the tools at once", () => {
  const gates = sampleGates();
  const durations = { build: 60, test: 400, clippy: 40, "verify:a": 100, "verify:b": 100, "verify:c": 100, "net:native": 200, "net:browser": 250 };
  const started = names(gatesToStart(gates, statesOf(gates), POOLS, durations));
  // build's path (60 + net:browser 250) and test's (400) both use target-debug: test has the longer path.
  assert.deepEqual(started, ["test", "web_build", "fmt", "wasm32"]);
  // Without durations every gate counts the same, and the build's chain (build -> verify) is longest.
  assert.deepEqual(names(gatesToStart(gates, statesOf(gates), POOLS, {})), ["build", "web_build", "fmt", "wasm32"]);
});

test("verify scripts fill the native lane but never share a resource", () => {
  const gates = sampleGates();
  const states = statesOf(gates, { fmt: "passed", build: "passed", wasm32: "running", web_build: "running", test: "running" });
  assert.deepEqual(names(gatesToStart(gates, states, { ...POOLS, native: 8 })), ["verify:a", "verify:b"]);
  assert.deepEqual(names(gatesToStart(gates, states, { ...POOLS, native: 1 })), ["verify:a"]);
  states.set("verify:b", "running");
  assert.deepEqual(names(gatesToStart(gates, states, { ...POOLS, native: 8 })), ["verify:a"]);
});

test("timing gates wait for every other gate, then run one at a time in list order", () => {
  const gates = sampleGates();
  const allPassed = Object.fromEntries(gates.map((gate) => [gate.name, "passed"]));
  const states = statesOf(gates, { ...allPassed, "net:native": "pending", "net:browser": "pending", "verify:c": "running" });
  assert.deepEqual(names(gatesToStart(gates, states, POOLS)), []);
  states.set("verify:c", "passed");
  assert.deepEqual(names(gatesToStart(gates, states, POOLS, { "net:browser": 999 })), ["net:native"]);
  states.set("net:native", "running");
  assert.deepEqual(names(gatesToStart(gates, states, POOLS)), []);
});

test("a failed need skips its dependents, and any failure skips the timing gates unless keepGoing", () => {
  const gates = sampleGates();
  const states = statesOf(gates, { build: "failed" });
  assert.deepEqual(
    blockedGates(gates, states).map((entry) => entry.name),
    ["verify:a", "verify:b", "verify:c", "net:native", "net:browser"],
  );
  assert.match(blockedGates(gates, states)[0].reason, /needs build, which failed/);
  const clippyFailed = statesOf(gates, { clippy: "failed" });
  assert.deepEqual(blockedGates(gates, clippyFailed).map((entry) => entry.name), ["net:native", "net:browser"]);
  assert.deepEqual(blockedGates(gates, clippyFailed, { keepGoing: true }), []);
});

test("a need left out of the selection skips the gate with the reason", () => {
  const gates = selectGates(sampleGates(), { skip: ["build"] });
  const blocked = blockedGates(gates, statesOf(gates));
  assert.equal(blocked[0].name, "verify:a");
  assert.match(blocked[0].reason, /needs build, which is not selected/);
});

test("the critical path adds the longest chain of dependents", () => {
  const paths = criticalPathSeconds(sampleGates(), { build: 10, "verify:a": 5, "net:native": 100, "net:browser": 7, web_build: 1 });
  assert.equal(paths.get("build"), 110);
  assert.equal(paths.get("web_build"), 31); // 1 + browser:a (unknown: 30)
});

test("in fast mode the arguments after -- replace the test gate's fastArgs", () => {
  const test = sampleGates().find((gate) => gate.name === "test");
  assert.deepEqual(commandFor(test, { fast: true, passedArgs: ["-p", "retreat_engine", "art_zones"] }), ["cargo", "test", "-p", "retreat_engine", "art_zones"]);
  assert.deepEqual(commandFor(test, { fast: true, passedArgs: null }), ["cargo", "test", "--workspace"]);
  assert.deepEqual(commandFor(test, { fast: false, passedArgs: ["-p", "x"] }), ["cargo", "test", "--workspace"]);
});

test("a gate covered by another selected gate is skipped; alone it runs", () => {
  const gates = expandGateList(
    [
      { name: "web_build", pool: "cargo", run: ["b"] },
      { name: "wasm32", pool: "cargo", mode: "both", coveredBy: "web_build", run: ["c"] },
    ],
    () => [],
  );
  assert.deepEqual(coveredGates(selectGates(gates)), [{ name: "wasm32", reason: "covered by web_build, which is in this run" }]);
  assert.deepEqual(coveredGates(selectGates(gates, { fast: true })), []);
  assert.deepEqual(coveredGates(selectGates(gates, { only: ["wasm32"] })), []);
  assert.throws(() => expandGateList([{ name: "x", pool: "tool", run: ["a"], coveredBy: "y" }], () => []), /coveredBy "y" must name another gate/);
});
