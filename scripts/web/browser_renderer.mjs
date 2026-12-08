// Which WebGL renderer a browser check draws with (the user's rule, 2026-12-08): the real GPU when
// the PC has one, SwiftShader (CPU WebGL2) only when it has none. Before, every check forced
// SwiftShader: a page drew at about one frame a second and one check took up to 34 minutes.
//
// `run_in_browser.mjs` starts the browser with the platform's default (on Windows ANGLE over
// Direct3D 11), reads the page's WebGL2 renderer string and, when that is not a hardware GPU,
// starts the browser again with SwiftShader. `RETREAT_BROWSER_RENDERER=gpu|swiftshader` (or the
// runner's `--renderer`) forces one; forcing `gpu` on a PC without one fails with that reason.
//
// Pure, so `browser_renderer.test.mjs` checks it (`node --test scripts/web/browser_renderer.test.mjs`).

/** The renderers a check can draw with. */
export const RENDERERS = ["gpu", "swiftshader"];

/** Browser flags for SwiftShader WebGL2 (the CPU renderer). */
export const SWIFTSHADER_FLAGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader"];

/** Browser flags for the GPU: none, the platform's default ANGLE backend picks it. */
export const GPU_FLAGS = [];

/** WebGL renderer strings that are a software renderer, not a GPU. */
const SOFTWARE_RENDERER_MARKERS = ["swiftshader", "basic render driver", "llvmpipe", "lavapipe", "softpipe", "software"];

/**
 * Whether a WebGL renderer string (`WEBGL_debug_renderer_info`'s unmasked renderer, or `null` when
 * the page has no WebGL2) is a hardware GPU.
 */
export function isHardwareRenderer(rendererString) {
  if (typeof rendererString !== "string" || rendererString.trim() === "") return false;
  const lower = rendererString.toLowerCase();
  return !SOFTWARE_RENDERER_MARKERS.some((marker) => lower.includes(marker));
}

/**
 * The renderer asked for: `RETREAT_BROWSER_RENDERER` or `--renderer`, else `auto`. Throws naming the
 * allowed values on anything else.
 */
export function requestedRenderer(value) {
  if (value === undefined || value === null || value === "" || value === "auto") return "auto";
  if (RENDERERS.includes(value)) return value;
  throw new Error(`unknown renderer "${value}": use auto, ${RENDERERS.join(" or ")}`);
}

/**
 * What to do after probing the default browser start: `{ use: "gpu" }`, `{ use: "swiftshader" }`
 * (start again with `SWIFTSHADER_FLAGS`) or `{ error }` (a forced GPU that is not there).
 */
export function chooseRenderer(requested, probedRenderer) {
  const hardware = isHardwareRenderer(probedRenderer);
  if (requested === "swiftshader") return { use: "swiftshader" };
  if (requested === "gpu" && !hardware) {
    return {
      error:
        `a GPU renderer was asked for (RETREAT_BROWSER_RENDERER=gpu or --renderer gpu) but the browser draws with ` +
        `"${probedRenderer ?? "no WebGL2"}"; use auto to fall back to SwiftShader`,
    };
  }
  return { use: hardware ? "gpu" : "swiftshader" };
}

/** Page expression that returns the WebGL2 renderer string, or `null` without WebGL2. */
export const RENDERER_PROBE_EXPRESSION =
  "(() => { const gl = document.createElement('canvas').getContext('webgl2'); if (!gl) return null; " +
  "const info = gl.getExtension('WEBGL_debug_renderer_info'); " +
  "return info ? gl.getParameter(info.UNMASKED_RENDERER_WEBGL) : gl.getParameter(gl.RENDERER); })()";
