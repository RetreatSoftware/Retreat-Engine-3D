// node --test scripts/checks/libm_scan.test.mjs
import assert from "node:assert/strict";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";

import { findLibmCalls, scanFolders } from "./libm_scan.mjs";

const calls = (source) => findLibmCalls(source).map((found) => found.call);

test("libm calls are found, qualified or not, with their f and l forms", () => {
  assert.deepEqual(calls("auto a = std::sin(x) + ::cosf(x) + atan2(y, x) + pow(x, 2) + std::lerp(a, b, t);"), [
    "std::sin", "::cosf", "atan2", "pow", "std::lerp",
  ]);
  assert.deepEqual(calls("using std::exp;"), ["std::exp"]);
  assert.deepEqual(calls("apply(&std::sin, x); (std::cos)(x); std::midpoint(a, b);"), ["std::sin", "std::cos", "std::midpoint"]);
});

test("exact functions, the own math, members, comments and strings are not libm", () => {
  const clean = [
    "std::sqrt(x); std::fabs(x); std::floor(x); std::abs(x);",
    "coresdk_math::sine(a); sine_cosine(a); arctangent2(y, x); lerp(a, b, t);",
    "world.log(message); log_->exp(2); engine::log(text); int tan; my_exp(1);",
    '// std::sin(x)\n/* pow(a,\n b) */ const char* s = "cos(x)"; char c = \'"\'; int big = 1\'000; std::sqrt(1);',
    'auto raw = R"x(sin(1))x";',
  ];
  for (const source of clean) assert.deepEqual(calls(source), [], source);
});

test("line numbers survive block comments", () => {
  assert.deepEqual(findLibmCalls("/* a\n b */\nstd::exp(1.0F);"), [{ line: 3, call: "std::exp" }]);
});

test("a planted call fails the scan, and so does a missing folder", () => {
  const folder = mkdtempSync(join(tmpdir(), "libm-scan-"));
  try {
    mkdirSync(join(folder, "src"));
    writeFileSync(join(folder, "src", "planted.cpp"), "float f(float x) {\n    return std::sin(x);\n}\n");
    const problems = scanFolders([folder, join(folder, "gone")]);
    assert.equal(problems.length, 2);
    assert.match(problems[0], /planted\.cpp:2: std::sin is libm/);
    assert.match(problems[1], /no such folder/);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

test("only src/ and include/ of a library are simulation: tests may compare with std::", () => {
  const folder = mkdtempSync(join(tmpdir(), "libm-scan-"));
  const planted = "float f(float x) {\n    return std::sin(x);\n}\n";
  try {
    for (const part of ["tests", "bench", "include/lib"]) mkdirSync(join(folder, part), { recursive: true });
    writeFileSync(join(folder, "tests", "trig_test.cpp"), planted);
    writeFileSync(join(folder, "bench", "bench.cpp"), planted);
    assert.deepEqual(scanFolders([folder]), []);
    writeFileSync(join(folder, "include", "lib", "planted.hpp"), planted);
    assert.equal(scanFolders([folder]).length, 1);
    rmSync(join(folder, "include"), { recursive: true });
    assert.match(scanFolders([folder])[0], /no src\/ or include/);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});
