// Run: node --test engine/retreat_engine_gpu/tools/glsl_bindings.test.mjs
import assert from "node:assert/strict";
import { test } from "node:test";
import { bindingType, checkAgainstInspector, mapUniforms, parseInspectorBindings, parseWgslBindings, toGlslEs300 } from "./glsl_bindings.mjs";

const wgsl = `
// @group(9) @binding(9) var commented: sampler;
@group(0) @binding(0) var<uniform> frame: Frame;
@binding(1) @group(1) var base: texture_2d<f32>;
@group(1) @binding(2) var base_sampler: sampler;
`;

test("declarations are read in either attribute order, not from comments", () => {
  assert.deepEqual(parseWgslBindings(wgsl), [
    { group: 0, binding: 0, name: "frame", space: "uniform", type: "Frame" },
    { group: 1, binding: 1, name: "base", space: "", type: "texture_2d<f32>" },
    { group: 1, binding: 2, name: "base_sampler", space: "", type: "sampler" },
  ]);
});

test("a binding Tint reports but the parser missed fails", () => {
  const used = parseInspectorBindings("Entry Point = vs_main\n\t[0][0]:\n\t\t resource_type = X\n\t[3][1]:\n");
  assert.throws(() => checkAgainstInspector(parseWgslBindings(wgsl), used, "s"), /3:1/);
});

test("Tint's blocks and combined samplers map to WGSL bindings", () => {
  const glsl = "layout(binding = 5, std140)\nuniform f_frame_block_ubo {\n  uvec4 inner[4];\n} v;\nuniform highp sampler2D f_base_base_sampler;\nuniform uint tint_immediates[1];\n";
  assert.deepEqual(mapUniforms(glsl, parseWgslBindings(wgsl), "fragment", "s"), [
    { name: "f_frame_block_ubo", group: 0, binding: 0, samplerGroup: -1, samplerBinding: -1 },
    { name: "f_base_base_sampler", group: 1, binding: 1, samplerGroup: 1, samplerBinding: 2 },
  ]);
});

test("an unknown uniform fails loudly", () => {
  assert.throws(() => mapUniforms("uniform highp sampler2D f_other_samp;\n", parseWgslBindings(wgsl), "fragment", "s"), /f_other_samp/);
});

test("ES 3.10 text becomes 3.00", () => {
  const out = toGlslEs300(
    "#version 310 es\nlayout(binding = 0, std140)\nuniform b {\n} v;\nlayout(location = 0) uniform uint tint_immediates[1];\nlayout(location = 0) out vec3 tint_interstage_location0;\nlayout(location = 0) in vec3 vs_main_loc0_Input;\n",
  );
  assert.equal(
    out,
    "#version 300 es\nlayout(std140)\nuniform b {\n} v;\nuniform uint tint_immediates[1];\nout vec3 tint_interstage_location0;\nlayout(location = 0) in vec3 vs_main_loc0_Input;\n",
  );
});

test("each declaration gets its binding type, and storage buffers are refused", () => {
  const types = parseWgslBindings(`
    @group(0) @binding(0) var<uniform> frame: Frame;
    @group(0) @binding(1) var shadow: texture_depth_2d;
    @group(0) @binding(2) var shadow_sampler: sampler_comparison;
    @group(1) @binding(0) var albedo: texture_2d<f32>;
    @group(1) @binding(1) var albedo_sampler: sampler;
  `).map((b) => bindingType(b, "t"));
  assert.deepEqual(types, ["Uniform", "DepthTexture", "ComparisonSampler", "Texture", "Sampler"]);
  const [storage] = parseWgslBindings("@group(0) @binding(0) var<storage, read> data: array<f32>;");
  assert.throws(() => bindingType(storage, "t"), /WebGL2 baseline/);
});

test("the frag_depth clamp takes the full depth range instead of a uniform nobody sets", () => {
  const source = "#version 310 es\nvoid main() {\n  gl_FragDepth = clamp(v, uintBitsToFloat(tint_immediates[0u]), uintBitsToFloat(tint_immediates[1u]));\n}\n";
  assert.equal(toGlslEs300(source), "#version 300 es\nvoid main() {\n  gl_FragDepth = clamp(v, 0.0f, 1.0f);\n}\n");
});

test("a frag_depth still read from that uniform fails the build", () => {
  assert.throws(() => toGlslEs300("#version 310 es\nvoid main() { gl_FragDepth = min(v, float(tint_immediates[0u])); }\n"), /tint_immediates/);
});
