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

test("medium risk adds ASan and the native verify scripts", () => {
  const expected = ["cpp_format", "cpp_native", "cpp_tidy", "cpp_web", "cpp_asan", "cpp_verify:outfit"];
  assert.deepEqual(names({ risk: "medium" }), expected);
  assert.deepEqual(names({ risk: "high" }), expected);
});

test("--fast is the format check and the tests of what changed", () => {
  assert.deepEqual(names({ fast: true }), ["cpp_format", "cpp_changed"]);
});

test("verify scripts without an app are refused", () => {
  assert.throws(() => cppGates({ verify: ["outfit"] }), /need the app/);
});
