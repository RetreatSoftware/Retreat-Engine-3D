// Pure text rules of the shader build (gen_shaders.mjs): rewriting Tint's GLSL ES 3.10 to 3.00 and mapping every
// uniform in it back to the WGSL `@group/@binding` it came from. Tint's GLSL `binding = N` numbers are its own
// per-stage renumbering, so they are dropped; the names are what identifies a binding, and every name must
// resolve or the build fails.

const stagePrefix = { vertex: "v", fragment: "f" };

/** The `@group/@binding` variables of a WGSL source: `[{ group, binding, name, type }]`. */
export function parseWgslBindings(wgsl) {
  const code = wgsl.replace(/\/\*[\s\S]*?\*\//g, " ").replace(/\/\/.*$/gm, "");
  const pattern = /((?:@(?:group|binding)\s*\(\s*\d+\s*\)\s*){2})var\s*(?:<([^>]*)>)?\s*(\w+)\s*:\s*([^;=]+);/g;
  return [...code.matchAll(pattern)].map(([, attributes, space, name, type]) => ({
    group: Number(/@group\s*\(\s*(\d+)/.exec(attributes)[1]),
    binding: Number(/@binding\s*\(\s*(\d+)/.exec(attributes)[1]),
    name,
    space: space?.split(",")[0].trim() ?? "",
    type: type.trim(),
  }));
}

/** The `BindingType` (gpu_types.hpp) of a parsed declaration; fails for what the WebGL2 baseline does not have. */
export function bindingType(declared, shader) {
  const { space, type, name } = declared;
  if (space === "uniform") return "Uniform";
  if (space === "" && type.startsWith("texture_depth")) return "DepthTexture";
  if (space === "" && type.startsWith("texture_") && !type.startsWith("texture_storage")) return "Texture";
  if (space === "" && type === "sampler_comparison") return "ComparisonSampler";
  if (space === "" && type === "sampler") return "Sampler";
  throw new Error(`${shader}: binding \`${name}\` (${space || type}) is not available under the WebGL2 baseline (uniform buffers, sampled textures and samplers only)`);
}

/** `[group][binding]` keys that `tint --dump-inspector-bindings` reports as used by some entry point. */
export function parseInspectorBindings(dump) {
  return new Set([...dump.matchAll(/^\s*\[(\d+)\]\[(\d+)\]:/gm)].map(([, group, binding]) => `${group}:${binding}`));
}

/** Fails when Tint sees a binding that the WGSL declarations above do not explain. */
export function checkAgainstInspector(declared, used, shader) {
  const known = new Set(declared.map((b) => `${b.group}:${b.binding}`));
  for (const key of used) {
    if (!known.has(key)) {
      throw new Error(`${shader}: Tint reports binding ${key} (group:binding) that no \`var\` declaration was parsed for; write it as \`@group(g) @binding(b) var name: type;\``);
    }
  }
}

/** GLSL ES 3.00 from Tint's ES 3.10: WebGL2 has no `binding` qualifiers and no interstage `location` qualifiers. */
export function toGlslEs300(source) {
  const start = source.indexOf("#version ");
  if (start < 0) throw new Error("toGlslEs300: Tint's output has no #version line");
  const translated = source
    .slice(start) // Tint prints a comment banner first; `#version` must be the first line
    .replace(/^#version .*$/m, "#version 300 es")
    .replace(/^layout\(binding = \d+, std140\)\s*$/gm, "layout(std140)")
    .replace(/^layout\(location = \d+\) (.*tint_interstage_location.*)$/gm, "$1")
    .replace(/^layout\(location = \d+\) (uniform .*tint_immediates.*)$/gm, "$1")
    // Tint clamps `frag_depth` to the viewport's depth range, which Dawn sets in a uniform. No backend of ours sets
    // one (it would read 0 and write depth 0 everywhere) and no pass narrows the range, so the range is written in.
    .replace(/uintBitsToFloat\(tint_immediates\[0u\]\), uintBitsToFloat\(tint_immediates\[1u\]\)/g, "0.0f, 1.0f")
;
  // Other immediates (a first instance) are right at the zero GL gives them; a depth range is not.
  if (/gl_FragDepth[^;]*tint_immediates/.test(translated)) {
    throw new Error("toGlslEs300: `frag_depth` still depends on tint_immediates, which the WebGL2 backend never sets; Tint's output changed");
  }
  return translated;
}

/**
 * Every uniform of one translated stage, mapped to WGSL bindings:
 * `{ name, group, binding }` for a block, `{ name, group, binding, samplerGroup, samplerBinding }` for a
 * (texture, sampler) pair that Tint merged into one `sampler*` uniform (no sampler: samplerGroup -1).
 */
export function mapUniforms(glsl, declared, stage, shader) {
  const prefix = `${stagePrefix[stage]}_`;
  const result = [];
  const fail = (name) => {
    throw new Error(`${shader} (${stage}): the GLSL uniform \`${name}\` matches no WGSL \`@group/@binding\` variable; Tint's naming changed or the shader uses an unsupported binding`);
  };
  for (const [, name] of glsl.matchAll(/^uniform (\w+)\s*\{/gm)) {
    const found = declared.find((b) => name === `${prefix}${b.name}_block_ubo`);
    if (!found) fail(name);
    result.push({ name, group: found.group, binding: found.binding, samplerGroup: -1, samplerBinding: -1 });
  }
  for (const [, type, name] of glsl.matchAll(/^uniform (?:(?:highp|mediump|lowp) )?(\w+) (\w+)(?:\[\d+\])?;/gm)) {
    if (name === "tint_immediates") continue;
    if (!type.startsWith("sampler") && !type.startsWith("isampler") && !type.startsWith("usampler")) fail(name);
    const textures = declared.filter((b) => b.type.startsWith("texture_"));
    const samplers = declared.filter((b) => b.type === "sampler" || b.type === "sampler_comparison");
    const matches = textures.flatMap((t) =>
      [null, ...samplers]
        .filter((s) => name === prefix + t.name + (s ? `_${s.name}` : ""))
        .map((s) => ({ name, group: t.group, binding: t.binding, samplerGroup: s?.group ?? -1, samplerBinding: s?.binding ?? -1 })),
    );
    if (matches.length !== 1) fail(name);
    result.push(matches[0]);
  }
  return result;
}
