// The C++ build of the browser page (migration task E3): `node scripts/web/build_web.mjs --cpp <web-dev|web-release> ...`
// calls `buildWebCpp` here. It builds the preset through the one entry point (`scripts/cpp/cpp.mjs`, never cmake), then
// fills a folder with what a browser needs: <app>.js and <app>.wasm (Emscripten output), index.html (web/index_cpp.html
// with the title and the app name filled in), retreat-server.json (`null`), the assets and a copy of scripts/verify as
// scripts/verify, so `?commands=<script>` can fetch a script. Serve it with `run_in_browser.mjs --web-dir <out>`.
//
//   node scripts/web/build_web.mjs --cpp web-dev [--app retreat_sandbox] [--title "<title>"] [--out target/web_cpp]
//        [--assets <dir>] [--licensed <dir>] [--scripts <dir> | --no-scripts] [--no-build] [--build-dir <the app's folder>]
//
// `--no-build` only assembles the folder from an existing build. `web-release` is the size-optimized build (`-Os`); its
// sizes are printed with the same rule as the Rust build (`web_sizes.mjs`), and every file that compresses well gets
// `.br` and `.gz` copies (compress_web.mjs), which the game server and the website send to browsers that take them. The page loads `<app>.js`, which loads
// `<app>.wasm` beside it.
// --assets (default sandbox/assets) is copied as assets/, --licensed as assets_licensed/ (`licensed://`) when it exists
// (a build with it must not be published). The page keeps asset files in the browser's art cache (web/asset_cache.js),
// named by the asset version.
import { execFileSync } from "node:child_process";
import { cpSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { assetsVersion } from "./asset_version.mjs";
import { compressWebFolder } from "./compress_web.mjs";
import { measureWebFolder, megabytes } from "./web_sizes.mjs";

const SCRIPT_FOLDER = dirname(fileURLToPath(import.meta.url));
const PAGE_TEMPLATE = join(SCRIPT_FOLDER, "..", "..", "web", "index_cpp.html");
const ASSET_CACHE_SCRIPT = join(SCRIPT_FOLDER, "..", "..", "web", "asset_cache.js");
const PRESETS = ["web-dev", "web-release"];
const USAGE =
  'usage: node build_web.mjs --cpp <web-dev|web-release> [--app <target name>] [--title "<page title>"] [--out <dir>] [--scripts <dir> | --no-scripts] [--assets <dir>] [--licensed <dir>] [--no-build] [--build-dir <dir>]';

function fail(message) {
  console.error(`build_web --cpp: ${message}`);
  process.exit(1);
}

/** Pure: reads the arguments after `--cpp`. Exported for the test. */
export function parseCppArguments(argv) {
  const options = { preset: null, app: "retreat_sandbox", title: "Retreat Engine Sandbox", out: "target/web_cpp", scripts: "scripts/verify", assets: "sandbox/assets", licensed: null, build: true, useScripts: true, buildDir: null };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    const value = () => argv[++index] ?? fail(`${argument} needs a value; ${USAGE}`);
    if (argument === "--cpp") options.preset = value();
    else if (argument === "--app") options.app = value();
    else if (argument === "--title") options.title = value();
    else if (argument === "--out") options.out = value();
    else if (argument === "--scripts") options.scripts = value();
    else if (argument === "--assets") options.assets = value();
    else if (argument === "--licensed") options.licensed = value();
    else if (argument === "--no-scripts") options.useScripts = false;
    else if (argument === "--no-build") options.build = false;
    else if (argument === "--build-dir") options.buildDir = value();
    else fail(`unknown argument ${argument}; ${USAGE}`);
  }
  if (!PRESETS.includes(options.preset)) fail(`--cpp needs one of ${PRESETS.join(", ")}; ${USAGE}`);
  if (!/^[A-Za-z0-9_-]+$/.test(options.app)) fail(`--app \`${options.app}\` is not a target name; ${USAGE}`);
  return options;
}

/** Pure: the page text for an app. */
export function pageFor(template, title, app, version) {
  const escaped = title.replace(/&/g, "&amp;").replace(/</g, "&lt;");
  return template.replaceAll("{{TITLE}}", () => escaped).replaceAll("{{WASM_NAME}}", () => app).replaceAll("{{ASSETS_VERSION}}", () => version);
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
  // Another repository names its own with --build-dir.
  const appFolder = options.buildDir ?? join("engine", "build", options.preset, options.app === "retreat_sandbox" ? "sandbox" : options.app);
  for (const file of [`${options.app}.js`, `${options.app}.wasm`]) {
    if (!existsSync(join(appFolder, file))) fail(`${join(appFolder, file)} is missing; build the ${options.preset} preset first (drop --no-build)`);
  }
  if (options.useScripts && !existsSync(options.scripts)) fail(`the directory \`${options.scripts}\` does not exist (run from the repository root)`);
  const out = resolve(options.out);
  rmSync(out, { recursive: true, force: true });
  mkdirSync(out, { recursive: true });
  for (const file of [`${options.app}.js`, `${options.app}.wasm`]) cpSync(join(appFolder, file), join(out, file));
  writeFileSync(join(out, "retreat-server.json"), "null\n");
  if (options.useScripts) {
    mkdirSync(join(out, "scripts"), { recursive: true });
    cpSync(options.scripts, join(out, "scripts", "verify"), { recursive: true });
  }
  if (!existsSync(options.assets)) fail(`the directory \`${options.assets}\` does not exist (run from the repository root)`);
  cpSync(options.assets, join(out, "assets"), { recursive: true });
  if (options.licensed && existsSync(options.licensed)) {
    cpSync(options.licensed, join(out, "assets_licensed"), { recursive: true });
    console.log(`build_web --cpp: copied licensed art from ${options.licensed} (local only: do not publish this build)`);
  } else if (options.licensed) {
    console.log(`build_web --cpp: no licensed art at ${options.licensed}; the build uses the placeholders`);
  }
  const version = assetsVersion(out, [join(out, "assets"), join(out, "assets_licensed")]);
  writeFileSync(join(out, "index.html"), pageFor(readFileSync(PAGE_TEMPLATE, "utf8"), options.title, options.app, version));
  cpSync(ASSET_CACHE_SCRIPT, join(out, "asset_cache.js"));
  // Only the build players get: compressing takes longer than a development build should.
  if (options.preset === "web-release") compressWebFolder(out, { gzip: true });
  const sizes = measureWebFolder(out);
  console.log(`build_web --cpp: built ${options.out} from the ${options.preset} preset`);
  console.log(`build_web --cpp: sizes: wasm ${megabytes(sizes.wasmBytes)}, ${sizes.files} files ${megabytes(sizes.uncompressedBytes)}, download ${megabytes(sizes.downloadBytes)}`);
}
