// Tests of the pure parts of build_web_cpp.mjs (migration task E3).
import assert from "node:assert/strict";
import { test } from "node:test";
import { pageFor, parseCppArguments } from "./build_web_cpp.mjs";

test("a preset is required and defaults fill the rest", () => {
  const options = parseCppArguments(["--cpp", "web-dev"]);
  assert.equal(options.preset, "web-dev");
  assert.equal(options.app, "retreat_sandbox");
  assert.equal(options.out, "target/web_cpp");
  assert.equal(options.build, true);
});

test("--no-build and --out are read", () => {
  const options = parseCppArguments(["--cpp", "web-release", "--no-build", "--out", "x/y"]);
  assert.equal(options.build, false);
  assert.equal(options.out, "x/y");
});

test("the page fills the title (escaped) and the wasm name", () => {
  const page = pageFor("<title>{{TITLE}}</title>{{WASM_NAME}}.js{{ASSETS_VERSION}}", "A <b>", "app", "v1");
  assert.equal(page, "<title>A &lt;b></title>app.jsv1");
});
