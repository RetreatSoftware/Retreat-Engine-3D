// node --test scripts/checks/cpp_gates.test.mjs
import assert from "node:assert/strict";
import { test } from "node:test";

import { cppGates } from "./cpp_gates.mjs";
import { expandGateList } from "./gate_list.mjs";
import { selectGates } from "./lane_plan.mjs";

const all = expandGateList(cppGates({ verify: ["outfit"], app: "app" }), () => []);
const names = (options) => selectGates(all, options).map((gate) => gate.name);

test("a check is the native and web tests; --fast is the tests of what changed", () => {
  assert.deepEqual(names({}), ["cpp_native", "cpp_web"]);
  assert.deepEqual(names({ fast: true }), ["cpp_changed"]);
});

test("format, tidy, ASan, release and verify gates run only when named", () => {
  assert.deepEqual(names({ only: ["cpp_format", "cpp_asan"] }), ["cpp_format", "cpp_asan"]);
  assert.deepEqual(names({ only: ["cpp_release_native", "cpp_release_web"] }), ["cpp_release_native", "cpp_release_web"]);
  assert.deepEqual(names({ only: ["cpp_verify:"] }), ["cpp_native", "cpp_verify:outfit"]);
});

test("verify scripts without an app are refused", () => {
  assert.throws(() => cppGates({ verify: ["outfit"] }), /need the app/);
});

test("simulation folders add the libm gate, run by name", () => {
  const scanned = expandGateList(cppGates({ simulationFolders: ["engine/retreat_engine_physics"] }), () => []);
  assert.equal(selectGates(scanned, { only: ["cpp_libm"] })[0].name, "cpp_libm");
  assert.equal(all.some((gate) => gate.name === "cpp_libm"), false);
});

test("tidy runs after the native build that regenerates its compile database", () => {
  assert.deepEqual(all.find((gate) => gate.name === "cpp_tidy").needs, ["cpp_native"]);
});
