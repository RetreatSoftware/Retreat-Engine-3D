// node --test scripts/web/browser_renderer.test.mjs
import assert from "node:assert/strict";
import { test } from "node:test";

import { chooseRenderer, isHardwareRenderer, requestedRenderer } from "./browser_renderer.mjs";

const AMD = "ANGLE (AMD, AMD Radeon RX 7600 (0x00007480) Direct3D11 vs_5_0 ps_5_0, D3D11)";
const SWIFTSHADER = "ANGLE (Google, Vulkan 1.3.0 (SwiftShader Device (Subzero) (0x0000C0DE)), SwiftShader driver)";
const WARP = "ANGLE (Microsoft, Microsoft Basic Render Driver (0x0000008C) Direct3D11 vs_5_0 ps_5_0, D3D11)";

test("a GPU is hardware, SwiftShader, WARP and no WebGL2 are not", () => {
  assert.equal(isHardwareRenderer(AMD), true);
  assert.equal(isHardwareRenderer(SWIFTSHADER), false);
  assert.equal(isHardwareRenderer(WARP), false);
  assert.equal(isHardwareRenderer("llvmpipe (LLVM 15.0.7, 256 bits)"), false);
  assert.equal(isHardwareRenderer(null), false);
  assert.equal(isHardwareRenderer(""), false);
});

test("auto draws on the GPU when there is one, else on SwiftShader", () => {
  assert.deepEqual(chooseRenderer("auto", AMD), { use: "gpu" });
  assert.deepEqual(chooseRenderer("auto", WARP), { use: "swiftshader" });
  assert.deepEqual(chooseRenderer("auto", null), { use: "swiftshader" });
});

test("a forced renderer wins, and a forced GPU that is not there is an error", () => {
  assert.deepEqual(chooseRenderer("swiftshader", AMD), { use: "swiftshader" });
  assert.deepEqual(chooseRenderer("gpu", AMD), { use: "gpu" });
  assert.match(chooseRenderer("gpu", WARP).error, /Basic Render Driver/);
});

test("the requested renderer is auto, gpu or swiftshader", () => {
  assert.equal(requestedRenderer(undefined), "auto");
  assert.equal(requestedRenderer("auto"), "auto");
  assert.equal(requestedRenderer("gpu"), "gpu");
  assert.equal(requestedRenderer("swiftshader"), "swiftshader");
  assert.throws(() => requestedRenderer("vulkan"), /unknown renderer "vulkan"/);
});
