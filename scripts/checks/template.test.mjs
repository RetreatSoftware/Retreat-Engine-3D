// node --test scripts/checks/template.test.mjs
import assert from "node:assert/strict";
import { dirname } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";

import { expandGateList } from "./gate_list.mjs";

test("the template for other repositories is a valid gate list with the Rust and C++ checks", async () => {
  process.env.RETREAT_CHECKS_DIR = dirname(fileURLToPath(import.meta.url));
  const { GATES, RUST_GATES } = await import("./template/all.mjs");
  const names = expandGateList(GATES, () => []).map((gate) => gate.name);
  assert.deepEqual(names, ["fmt", "test", "clippy", "wasm32", "cpp_format", "cpp_native", "cpp_tidy", "cpp_web", "cpp_asan", "cpp_changed", "cpp_release_native", "cpp_release_web"]);
  assert.deepEqual(RUST_GATES, names.filter((name) => !name.startsWith("cpp_")));
});
