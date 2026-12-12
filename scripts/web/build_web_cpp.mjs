// The C++ build of the browser page (migration task E3): `node scripts/web/build_web.mjs --cpp <web-dev|web-release> ...`
// calls `buildWebCpp` here. It builds the preset through the one entry point (`scripts/cpp/cpp.mjs`, never cmake), then
// fills a folder with what a browser needs: <app>.js and <app>.wasm (Emscripten output), index.html (web/index_cpp.html
// with the title and the app name filled in), retreat-server.json (`null`), the assets and a copy of scripts/verify as
// scripts/verify, so `?commands=<script>` can fetch a script. Serve it with `run_in_browser.mjs --web-dir <out>`.
//
//   node scripts/web/build_web.mjs --cpp web-dev [--app retreat_sandbox] [--title "<title>"] [--out target/web_cpp]
//        [--scripts <dir> | --no-scripts] [--no-build]
//
// `--no-build` only assembles the folder from an existing build. `web-release` is the size-optimized build (`-Os`); its
// sizes are printed with the same rule as the Rust build (`web_sizes.mjs`). The page loads `<app>.js`, which loads
// `<app>.wasm` beside it.
import { execFileSync } from "node:child_process";
import { cpSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { measureWebFolder, megabytes } from "./web_sizes.mjs";

const SCRIPT_FOLDER = dirname(fileURLToPath(import.meta.url));
const PAGE_TEMPLATE = join(SCRIPT_FOLDER, "..", "..", "web", "index_cpp.html");
const PRESETS = ["web-dev", "web-release"];
const USAGE =
  'usage: node build_web.mjs --cpp <web-dev|web-release> [--app <target name>] [--title "<page title>"] [--out <dir>] [--scripts <dir> | --no-scripts] [--assets <dir>] [--no-build]';

function fail(message) {
  console.error(`build_web --cpp: ${message}`);
  process.exit(1);
}

/** Pure: reads the arguments after `--cpp`. Exported for the test. */
export function parseCppArguments(argv) {
  const options = { preset: null, app: "retreat_sandbox", title: "Retreat Engine Sandbox", out: "target/web_cpp", scripts: "scripts/verify", assets: "sandbox/assets", build: true, useScripts: true };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    const value = () => argv[++index] ?? fail(`${argument} needs a value; ${USAGE}`);
    if (argument === "--cpp") options.preset = value();
    else if (argument === "--app") options.app = value();
    else if (argument === "--title") options.title = value();
    else if (argument === "--out") options.out = value();
    else if (argument === "--scripts") options.scripts = value();
    else if (argument === "--assets") options.assets = value();
    else if (argument === "--no-scripts") options.useScripts = false;
    else if (argument === "--no-build") options.build = false;
    else fail(`unknown argument ${argument}; ${USAGE}`);
  }
  if (!PRESETS.includes(options.preset)) fail(`--cpp needs one of ${PRESETS.join(", ")}; ${USAGE}`);
  if (!/^[A-Za-z0-9_-]+$/.test(options.app)) fail(`--app \`${options.app}\` is not a target name; ${USAGE}`);
  return options;
}

/** Pure: the page text for an app. */
export function pageFor(template, title, app) {
  const escaped = title.replace(/&/g, "&amp;").replace(/</g, "&lt;");
  return template.replaceAll("{{TITLE}}", () => escaped).replaceAll("{{WASM_NAME}}", () => app);
}

export function buildWebCpp(argv) {
  const options = parseCppArguments(argv);
  if (options.build) {
    try {
      execFileSync("node", ["scripts/cpp/cpp.mjs", "build", options.preset], { stdio: "inherit", windowsHide: true });
    } catch {
      fail(`\`node scripts/cpp/cpp.mjs build ${options.preset}\` failed; its messages are above`);
    }
  }
  // The app's folder in the build: engine/build/<preset>/<folder>/<app>.js (the sandbox is in `sandbox/`).
  const appFolder = join("engine", "build", options.preset, options.app === "retreat_sandbox" ? "sandbox" : options.app);
  for (const file of [`${options.app}.js`, `${options.app}.wasm`]) {
    if (!existsSync(join(appFolder, file))) fail(`${join(appFolder, file)} is missing; build the ${options.preset} preset first (drop --no-build)`);
  }
  if (options.useScripts && !existsSync(options.scripts)) fail(`the directory \`${options.scripts}\` does not exist (run from the repository root)`);
  const out = resolve(options.out);
  rmSync(out, { recursive: true, force: true });
  mkdirSync(out, { recursive: true });
  for (const file of [`${options.app}.js`, `${options.app}.wasm`]) cpSync(join(appFolder, file), join(out, file));
  writeFileSync(join(out, "retreat-server.json"), "null\n");
  writeFileSync(join(out, "index.html"), pageFor(readFileSync(PAGE_TEMPLATE, "utf8"), options.title, options.app));
  if (options.useScripts) {
    mkdirSync(join(out, "scripts"), { recursive: true });
    cpSync(options.scripts, join(out, "scripts", "verify"), { recursive: true });
  }
  if (!existsSync(options.assets)) fail(`the directory \`${options.assets}\` does not exist (run from the repository root)`);
  cpSync(options.assets, join(out, "assets"), { recursive: true });
  const sizes = measureWebFolder(out);
  console.log(`build_web --cpp: built ${options.out} from the ${options.preset} preset`);
  console.log(`build_web --cpp: sizes: wasm ${megabytes(sizes.wasmBytes)}, ${sizes.files} files ${megabytes(sizes.uncompressedBytes)}`);
}
