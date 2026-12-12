// node --test scripts/checks/cpp_gates.test.mjs
import assert from "node:assert/strict";
import { test } from "node:test";

import { cppGates } from "./cpp_gates.mjs";
import { expandGateList } from "./gate_list.mjs";
import { selectGates } from "./lane_plan.mjs";

const all = expandGateList(cppGates({ verify: ["outfit"], app: "app" }), () => []);
const names = (options) => selectGates(all, options).map((gate) => gate.name);

test("low risk is format, tidy, native tests and web tests", () => {
  assert.deepEqual(names({ risk: "low" }), ["cpp_format", "cpp_native", "cpp_tidy", "cpp_web"]);
});

test("medium risk adds ASan, the release tests and the native verify scripts", () => {
  const expected = ["cpp_format", "cpp_native", "cpp_tidy", "cpp_web", "cpp_asan", "cpp_release_native", "cpp_release_web", "cpp_verify:outfit"];
  assert.deepEqual(names({ risk: "medium" }), expected);
  assert.deepEqual(names({ risk: "high" }), expected);
});

test("--fast is the format check and the tests of what changed", () => {
  assert.deepEqual(names({ fast: true }), ["cpp_format", "cpp_changed"]);
});

test("verify scripts without an app are refused", () => {
  assert.throws(() => cppGates({ verify: ["outfit"] }), /need the app/);
});

test("a change under a simulation-math path adds the release tests at low risk, and only then", () => {
  const withMath = expandGateList(cppGates({ simulationMath: ["cpp/retreat_coresdk_rng/**"] }), () => []);
  const lowNames = (changed) => selectGates(withMath, { risk: "low", changed }).map((gate) => gate.name);
  assert.deepEqual(lowNames(["cpp/retreat_coresdk_rng/src/rng.cpp"]), ["cpp_format", "cpp_native", "cpp_tidy", "cpp_web", "cpp_release_native", "cpp_release_web"]);
  assert.deepEqual(lowNames(["README.md"]), ["cpp_format", "cpp_native", "cpp_tidy", "cpp_web"]);
  assert.deepEqual(lowNames(null), ["cpp_format", "cpp_native", "cpp_tidy", "cpp_web"]);
  assert.equal(lowNames({ error: "git failed" }).includes("cpp_release_web"), true, "unknown changes never skip the release tests");
});

test("without a simulation-math list the release tests start at medium", () => {
  assert.equal(names({ risk: "low", changed: ["engine/retreat_engine_physics/src/world.cpp"] }).includes("cpp_release_native"), false);
});

test("simulation folders add the libm gate at every risk and in --fast", () => {
  const scanned = expandGateList(cppGates({ simulationFolders: ["engine/retreat_engine_physics"] }), () => []);
  assert.equal(selectGates(scanned, { risk: "low" })[0].name, "cpp_libm");
  assert.equal(selectGates(scanned, { fast: true })[0].name, "cpp_libm");
  assert.equal(names({ risk: "low" }).includes("cpp_libm"), false);
});

test("tidy runs after the native build that regenerates its compile database", () => {
  assert.deepEqual(all.find((gate) => gate.name === "cpp_tidy").needs, ["cpp_native"]);
});
