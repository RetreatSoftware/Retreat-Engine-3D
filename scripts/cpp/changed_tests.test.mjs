// node --test scripts/cpp/changed_tests.test.mjs
import assert from "node:assert/strict";
import { test } from "node:test";

import { cppChanges, selectTests } from "./changed_tests.mjs";

const target = (name, dir, dependencies = []) => ({ id: name, name, dir, dependencies });
const targets = [
  target("math", "retreat_engine_math"),
  target("math_test", "retreat_engine_math", ["math"]),
  target("physics", "retreat_engine_physics", ["math"]),
  target("physics_test", "retreat_engine_physics", ["physics"]),
  target("ui", "retreat_engine_ui"),
  target("ui_test", "retreat_engine_ui", ["ui"]),
];

test("Rust, documentation and other folders are not C++ changes", () => {
  assert.deepEqual(cppChanges(["crates/x/src/lib.rs", "engine/README.md", "scripts/web/a.mjs"]), []);
  assert.deepEqual(selectTests(["CLAUDE.md"], targets), { all: false, tests: [] });
});

test("a library's change runs its tests and the tests of what links it", () => {
  assert.deepEqual(selectTests(["engine/retreat_engine_math/include/v.hpp"], targets).tests, ["math_test", "physics_test"]);
  assert.deepEqual(selectTests(["engine/retreat_engine_ui/src/panel.cpp"], targets).tests, ["ui_test"]);
});

test("a change outside every library runs all tests", () => {
  for (const path of ["engine/CMakeLists.txt", "engine/cmake/retreat_targets.cmake", "engine/vcpkg.json", "scripts/cpp/cpp.mjs"]) {
    assert.deepEqual(selectTests([path], targets), { all: true }, path);
  }
});
