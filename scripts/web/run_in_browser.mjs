#!/usr/bin/env node
// Runs a command script in the browser build of the sandbox, in a headless Chrome or Edge,
// and reports the result like a native run: exit code 0 when the script passes, 1 when it fails.
//
//   node scripts/web/run_in_browser.mjs scripts/verify/physics_boxes.cmds [--seed 0]
//
//   node scripts/web/run_in_browser.mjs scripts/verify/browser/text_field_page.cmds --type-into-field "Ada"
//
//   node scripts/web/run_in_browser.mjs <script.cmds> --measure
//
// `--measure` prints a `measure` line at every page `perf-counts` line (a mark the script
// sets with `perf.counts`): seconds since the page opened, bytes downloaded so far by kind and the
// private memory of the browser's GPU and renderer processes (`load_measure.mjs`; scaling plan S2).
//
// `--type-into-field <text>` types the text (as trusted input, like a keyboard or an IME) into the
// page input over the game's text field once the script has given that field the focus.
//
//   node scripts/web/run_in_browser.mjs <script.cmds> --url https://192.168.1.20:8443/ [--query real_time=1]
//
// `--url` opens a page that a game server serves (--serve-web) instead of serving target/web here, and
// passes the certificate warning the way a player does (Advanced, Proceed). The script must be in the
// served directory.
//
// Before: scripts/web/build.sh (fills target/web). Needs Node 22+ (built-in fetch and WebSocket)
// and Chrome, Chromium or Edge (found automatically, or set RETREAT_BROWSER=<path to binary>).
// No npm packages.
//
// What it does:
// 1. Serves target/web on a free localhost port (its own tiny static server).
// 2. Starts the browser headless on the PC's GPU, or on SwiftShader (CPU WebGL2) when there is none
//    (`browser_renderer.mjs`, the user's rule of 2026-12-08), and prints which renderer it uses
//    (`run_in_browser: renderer gpu|swiftshader (<WebGL renderer>)`). `--renderer gpu|swiftshader`
//    or `RETREAT_BROWSER_RENDERER` forces one. Pixels differ between renderers: compare pictures only
//    within one renderer.
// 3. Opens /?commands=<script>&seed=<n> and polls window.__retreat.status() through the
//    Chrome DevTools Protocol until the script passed or failed.
// 4. Saves every snapshot the script took to target/snapshots/web/<name>.png and prints the
//    page's errors and `state.hash` lines.
//
// Any number of runs may have a browser open at once (the user's rule of 2026-12-08; the limit of one
// browser at once, 2026-12-03, is gone). Each run ends its browser's whole process tree and deletes
// its profile on every way out (pass, fail, timeout, an error or a signal: `endBrowser`). A script
// that starts this runner must end the runner's whole process tree (on Windows, killing the runner
// alone leaves its browser running).
//
// Each run's browser profile is a fresh temp folder that the run deletes when its browser has ended
// (`browser_profiles.mjs`; before, every run left 0.1-0.6 GB behind).

import { spawn, spawnSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { extname, join, normalize, resolve } from "node:path";

import { createBrowserProfile, removeBrowserProfile, removeStaleBrowserProfiles } from "./browser_profiles.mjs";
import {
  GPU_FLAGS,
  RENDERER_PROBE_EXPRESSION,
  SWIFTSHADER_FLAGS,
  chooseRenderer,
  requestedRenderer,
} from "./browser_renderer.mjs";
import { DownloadTally, browserMemory, groupLine, measureLine } from "./load_measure.mjs";

// The browser this run started and its profile folder. Both are given back on every way out: pass,
// fail, timeout, an error or a signal (`endBrowser`).
let runningBrowser = null;
let browserProfile = null;

/**
 * Ends the browser and every process it started, then deletes its profile.
 * Synchronous, so it also runs in the `exit` handler. On Windows only a tree kill ends Chrome's own
 * processes for sure, and the profile can be deleted only once they have ended.
 */
function endBrowser() {
  if (runningBrowser && runningBrowser.exitCode === null && runningBrowser.signalCode === null) {
    if (process.platform === "win32") {
      spawnSync("taskkill", ["/PID", String(runningBrowser.pid), "/T", "/F"], { stdio: "ignore" });
    } else {
      runningBrowser.kill("SIGKILL");
    }
  }
  runningBrowser = null;
  removeBrowserProfile(browserProfile);
  browserProfile = null;
}
process.on("exit", endBrowser);
for (const signal of ["SIGINT", "SIGTERM", "SIGHUP", "SIGBREAK"]) {
  process.on(signal, () => {
    endBrowser();
    process.exit(1);
  });
}

const WEB_DIR = resolve("target/web");
const SNAPSHOT_DIR = resolve("target/snapshots/web");
const POLL_INTERVAL_MS = 500;
const DEFAULT_TIMEOUT_SECONDS = 300;
// Long enough for the page to load between two clicks on the certificate warning.
const CERTIFICATE_CLICK_INTERVAL_MS = 1000;
const CERTIFICATE_TIMEOUT_MS = 60_000;
const MIME_TYPES = {
  ".html": "text/html; charset=utf-8",
  ".js": "text/javascript; charset=utf-8",
  ".wasm": "application/wasm",
  ".png": "image/png",
  ".glb": "model/gltf-binary",
  ".gltf": "model/gltf+json",
};

function usage(message) {
  console.error(`run_in_browser: ${message}`);
  console.error("usage: node scripts/web/run_in_browser.mjs <script.cmds> [--seed <n>] [--timeout <seconds>] [--query <extra URL query>] [--size <width>x<height>] [--click-for-pointer-lock] [--type-into-field <text>] [--url <https page of a game server>] [--measure] [--renderer auto|gpu|swiftshader]");
  process.exit(2);
}

function parseArguments(argv) {
  const options = { script: null, seed: "0", timeoutSeconds: DEFAULT_TIMEOUT_SECONDS, query: "", size: "1280,720", clickForPointerLock: false, typeIntoField: null, url: null, measure: false, renderer: process.env.RETREAT_BROWSER_RENDERER };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    if (argument === "--seed") options.seed = argv[++index] ?? usage("--seed needs a value");
    else if (argument === "--timeout") options.timeoutSeconds = Number(argv[++index]);
    else if (argument === "--query") options.query = argv[++index] ?? usage("--query needs a value");
    else if (argument === "--size") {
      // The window (and so the canvas) size: fewer pixels cost a software renderer fewer seconds a frame.
      const match = /^(\d{3,4})x(\d{3,4})$/.exec(argv[++index] ?? "");
      if (!match) usage("--size needs <width>x<height>, e.g. 960x540");
      options.size = `${match[1]},${match[2]}`;
    }
    else if (argument === "--click-for-pointer-lock") options.clickForPointerLock = true;
    else if (argument === "--type-into-field") options.typeIntoField = argv[++index] ?? usage("--type-into-field needs a value");
    else if (argument === "--measure") options.measure = true;
    else if (argument === "--renderer") options.renderer = argv[++index] ?? usage("--renderer needs auto, gpu or swiftshader");
    else if (argument === "--url") options.url = argv[++index] ?? usage("--url needs a value");
    else if (argument.startsWith("--")) usage(`unknown option ${argument}`);
    else options.script = argument.replaceAll("\\", "/");
  }
  if (!options.script) usage("missing the script path");
  if (!options.url) {
    if (!existsSync(join(WEB_DIR, "index.html"))) usage("target/web is empty; run scripts/web/build.sh first");
    if (!existsSync(join(WEB_DIR, options.script))) usage(`${options.script} is not in target/web (build.sh copies scripts/verify)`);
  }
  return options;
}

function startStaticServer() {
  const server = createServer((request, response) => {
    const path = normalize(decodeURIComponent(new URL(request.url, "http://x").pathname)).replace(/^[/\\]+/, "");
    const file = join(WEB_DIR, path === "" ? "index.html" : path);
    if (!file.startsWith(WEB_DIR) || !existsSync(file)) {
      response.writeHead(404).end("not found");
      return;
    }
    response.writeHead(200, { "content-type": MIME_TYPES[extname(file)] ?? "text/plain; charset=utf-8" });
    response.end(readFileSync(file));
  });
  return new Promise((resolveServer) => server.listen(0, "127.0.0.1", () => resolveServer(server)));
}

function findBrowser() {
  const candidates = [
    process.env.RETREAT_BROWSER,
    "C:/Program Files/Google/Chrome/Application/chrome.exe",
    "C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe",
    "/usr/bin/google-chrome",
    "/usr/bin/chromium",
    "/usr/bin/chromium-browser",
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
  ];
  const found = candidates.find((candidate) => candidate && existsSync(candidate));
  if (!found) usage("no Chrome/Chromium/Edge found; set RETREAT_BROWSER=<path to the browser binary>");
  return found;
}

/** Starts the browser and resolves with its DevTools WebSocket URL. */
function launchBrowser(binary, windowSize, rendererFlags) {
  removeStaleBrowserProfiles();
  const profile = createBrowserProfile();
  browserProfile = profile;
  const browser = spawn(binary, [
    "--headless=new",
    "--remote-debugging-port=0",
    `--user-data-dir=${profile}`,
    ...rendererFlags,
    `--window-size=${windowSize}`,
    "--no-first-run",
    "--no-default-browser-check",
    "about:blank",
  ]);
  runningBrowser = browser;
  return new Promise((resolveUrl, rejectUrl) => {
    let output = "";
    browser.stderr.on("data", (chunk) => {
      output += chunk;
      const match = output.match(/DevTools listening on (ws:\/\/\S+)/);
      if (match) resolveUrl({ browser, devtoolsUrl: match[1] });
    });
    browser.on("exit", (code) => rejectUrl(new Error(`browser exited (${code}) before DevTools started:\n${output}`)));
  });
}

/** A minimal Chrome DevTools Protocol client over the browser's WebSocket. */
async function connectDevtools(url) {
  const socket = new WebSocket(url);
  await new Promise((resolveOpen, rejectOpen) => {
    socket.onopen = resolveOpen;
    socket.onerror = rejectOpen;
  });
  let nextId = 1;
  const pending = new Map();
  const listeners = [];
  socket.onmessage = (event) => {
    const message = JSON.parse(event.data);
    if (message.id && pending.has(message.id)) {
      const { resolveCall, rejectCall } = pending.get(message.id);
      pending.delete(message.id);
      if (message.error) rejectCall(new Error(JSON.stringify(message.error)));
      else resolveCall(message.result);
    } else if (message.method) {
      for (const listener of listeners) listener(message);
    }
  };
  return {
    call(method, params = {}, sessionId = undefined) {
      const id = nextId++;
      socket.send(JSON.stringify({ id, method, params, sessionId }));
      return new Promise((resolveCall, rejectCall) => pending.set(id, { resolveCall, rejectCall }));
    },
    onEvent(listener) {
      listeners.push(listener);
    },
    close() {
      socket.close();
    },
  };
}

/**
 * Clicks through the browser's certificate warning ("Advanced", then "Proceed"), like a player, and
 * checks that the page behind it may use WebTransport. No browser flag ignores certificate errors.
 *
 * It clicks again until the page is there: Chrome sometimes drops a click on a warning it has only
 * just shown and stays on it (seen about once in 40 runs; the check then failed with "the page did
 * not load after the certificate warning").
 */
async function passCertificateWarning(evaluate) {
  const pause = () => new Promise((wait) => setTimeout(wait, CERTIFICATE_CLICK_INTERVAL_MS));
  const deadline = Date.now() + CERTIFICATE_TIMEOUT_MS;
  let clicks = 0;
  while (Date.now() < deadline) {
    await pause();
    const page = await evaluate(
      "document.getElementById('retreat-canvas') ? { secure: window.isSecureContext, webTransport: typeof WebTransport } : null",
    ).catch(() => null);
    if (page) {
      console.log(`run_in_browser: passed the certificate warning (${clicks} click(s)); secure context ${page.secure}, WebTransport ${page.webTransport}`);
      return;
    }
    const clicked = await evaluate(
      "(() => { const link = document.getElementById('proceed-link'); if (!link) return false; if (document.getElementById('details')?.classList.contains('hidden')) document.getElementById('details-button')?.click(); link.click(); return true; })()",
    ).catch(() => false);
    if (clicked) clicks += 1;
  }
  const shown = await evaluate("`${location.href} \"${document.title}\"`").catch((error) => `unreadable: ${error.message}`);
  throw new Error(
    clicks === 0
      ? `the browser showed no certificate warning to click through within ${CERTIFICATE_TIMEOUT_MS / 1000} s; it shows ${shown}`
      : `the page did not load after the certificate warning (${clicks} clicks in ${CERTIFICATE_TIMEOUT_MS / 1000} s); it shows ${shown}`,
  );
}

/** The page's WebGL2 renderer string in a blank tab (`null` without WebGL2). */
async function probeRenderer(devtools) {
  const { targetId } = await devtools.call("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await devtools.call("Target.attachToTarget", { targetId, flatten: true });
  const { result } = await devtools.call(
    "Runtime.evaluate",
    { expression: RENDERER_PROBE_EXPRESSION, returnByValue: true },
    sessionId,
  );
  await devtools.call("Target.closeTarget", { targetId });
  return result?.value ?? null;
}

/**
 * Starts the browser on the GPU, or on SwiftShader when the PC has none or it was asked for
 * (`browser_renderer.mjs`), prints the renderer and resolves with the browser and its DevTools client.
 */
async function startBrowserWithRenderer(binary, options) {
  const requested = requestedRenderer(options.renderer);
  if (requested !== "swiftshader") {
    const { browser, devtoolsUrl } = await launchBrowser(binary, options.size, GPU_FLAGS);
    const devtools = await connectDevtools(devtoolsUrl);
    const probed = await probeRenderer(devtools);
    const choice = chooseRenderer(requested, probed);
    if (choice.error) throw new Error(choice.error);
    if (choice.use === "gpu") {
      console.log(`run_in_browser: renderer gpu (${probed})`);
      return { browser, devtools };
    }
    console.log(`run_in_browser: no GPU in the browser (${probed ?? "no WebGL2"}); starting again on SwiftShader`);
    devtools.close();
    endBrowser();
  }
  const { browser, devtoolsUrl } = await launchBrowser(binary, options.size, SWIFTSHADER_FLAGS);
  const devtools = await connectDevtools(devtoolsUrl);
  console.log(`run_in_browser: renderer swiftshader (${await probeRenderer(devtools)})`);
  return { browser, devtools };
}

async function main() {
  const options = parseArguments(process.argv.slice(2));
  const server = options.url ? null : await startStaticServer();
  const origin = options.url ? options.url.replace(/\/+$/, "") : `http://127.0.0.1:${server.address().port}`;
  const { browser, devtools } = await startBrowserWithRenderer(findBrowser(), options);

  const pageUrl = `${origin}/?commands=${encodeURIComponent(options.script)}&seed=${options.seed}${options.query ? `&${options.query}` : ""}`;
  const { targetId } = await devtools.call("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await devtools.call("Target.attachToTarget", { targetId, flatten: true });
  const tally = new DownloadTally();
  let marks = 0;
  let openedAt = Date.now();
  devtools.onEvent((message) => {
    if (message.sessionId !== sessionId) return;
    if (message.method === "Network.responseReceived") {
      tally.responseReceived(message.params.requestId, message.params.response.url);
      return;
    }
    if (message.method === "Network.loadingFinished") {
      tally.loadingFinished(message.params.requestId, message.params.encodedDataLength);
      return;
    }
    // Uncaught exceptions and unhandled promise rejections (for example a WebTransport session that
    // failed) never reach console.error, so without this a failed connection is silent.
    if (message.method === "Runtime.exceptionThrown") {
      const details = message.params.exceptionDetails;
      console.log(`[page] EXCEPTION ${details.exception?.description ?? details.text}`);
      return;
    }
    if (message.method !== "Runtime.consoleAPICalled") return;
    const text = message.params.args.map((arg) => arg.value ?? arg.description ?? "").join(" ");
    if (/ERROR|WARN|state\.hash|panicked|net-body|net-state|net-stats|net client|still waiting|prefab `|perf-/.test(text)) console.log(`[page] ${text.replace(/%c/g, "")}`);
    if (options.measure && /perf-counts/.test(text)) {
      marks += 1;
      const seconds = (Date.now() - openedAt) / 1000;
      console.log(`run_in_browser: ${measureLine(marks, seconds, tally, browserMemory(browserProfile))}`);
      console.log(`run_in_browser: ${groupLine(marks, tally)}`);
    }
  });
  await devtools.call("Runtime.enable", {}, sessionId);
  if (options.measure) await devtools.call("Network.enable", {}, sessionId);
  openedAt = Date.now();
  await devtools.call("Page.navigate", { url: pageUrl }, sessionId);
  console.log(`run_in_browser: ${pageUrl}`);

  const evaluate = async (expression) => {
    const { result, exceptionDetails } = await devtools.call(
      "Runtime.evaluate",
      { expression, awaitPromise: true, returnByValue: true },
      sessionId,
    );
    if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
    return result.value;
  };

  if (options.url) await passCertificateWarning(evaluate);

  const deadline = Date.now() + options.timeoutSeconds * 1000;
  let status = { script: "loading" };
  let typed = false;
  while (Date.now() < deadline) {
    status = await evaluate("window.__retreat ? window.__retreat.status() : { script: 'loading' }").catch(() => status);
    if (status.script === "passed" || status.script === "failed" || status.script === "none") break;
    // `--type-into-field`: once the game has given a text field the focus (the page's own <input>
    // over it, see web/index.html), type into it the way a keyboard or IME does (trusted input).
    if (options.typeIntoField !== null && !typed) {
      const focused = await evaluate("document.activeElement?.classList.contains('retreat-text-field') ?? false").catch(() => false);
      if (focused) {
        await devtools.call("Input.insertText", { text: options.typeIntoField }, sessionId);
        typed = true;
        console.log(`run_in_browser: typed ${JSON.stringify(options.typeIntoField)} into the focused text field`);
      }
    }
    await new Promise((wait) => setTimeout(wait, POLL_INTERVAL_MS));
  }

  const names = (await evaluate("window.__retreat ? window.__retreat.snapshotNames() : []").catch(() => [])) ?? [];
  mkdirSync(SNAPSHOT_DIR, { recursive: true });
  for (const name of names) {
    const dataUrl = await evaluate(`window.__retreat.snapshotPng(${JSON.stringify(name)})`);
    const file = join(SNAPSHOT_DIR, `${name}.png`);
    writeFileSync(file, Buffer.from(dataUrl.split(",")[1], "base64"));
    console.log(`run_in_browser: snapshot ${file}`);
  }

  // A browser grants the pointer lock only after a click: the script has asked for the capture, so a
  // real click (a trusted input event) on the canvas must end with the canvas holding the lock.
  let pointerLockFailure = null;
  if (options.clickForPointerLock && status.script === "passed") {
    const holder = () => evaluate("document.pointerLockElement?.id ?? null");
    const before = await holder();
    const { x, y } = await evaluate(
      "(() => { const r = document.getElementById('retreat-canvas').getBoundingClientRect(); return { x: r.x + r.width / 2, y: r.y + r.height / 2 }; })()",
    );
    let after = before;
    for (let attempt = 0; attempt < 10 && after !== "retreat-canvas"; attempt += 1) {
      for (const type of ["mousePressed", "mouseReleased"]) {
        await devtools.call("Input.dispatchMouseEvent", { type, x, y, button: "left", clickCount: 1 }, sessionId);
        await new Promise((wait) => setTimeout(wait, 300));
      }
      after = await holder();
    }
    console.log(`run_in_browser: pointer lock before a click ${before}, after ${after}`);
    if (after !== "retreat-canvas") pointerLockFailure = "a click did not give the canvas the pointer lock";
  }

  // Browser audio waits for a user gesture: report the audio contexts before and after a real
  // key press (a trusted input event), so the page's resume-on-gesture handling is visible.
  const audioBefore = await evaluate("window.__retreat.audioState()").catch(() => []);
  if (audioBefore.length > 0) {
    for (const type of ["keyDown", "keyUp"]) {
      await devtools.call("Input.dispatchKeyEvent", { type, key: "a", code: "KeyA", text: "a" }, sessionId);
    }
    await new Promise((wait) => setTimeout(wait, 300));
    const audioAfter = await evaluate("window.__retreat.audioState()").catch(() => []);
    console.log(
      `run_in_browser: audio contexts before a key press ${JSON.stringify(audioBefore)}, after ${JSON.stringify(audioAfter)}`,
    );
  }

  // A network client: what the page's datagram stream did (written, done, most waiting at once,
  // dropped because the queue was full), so a check can require that sends never pile up
  // (`web/index.html`, `DATAGRAM_QUEUE`).
  const sending = await evaluate("window.__retreatNet?.sendStats?.() ?? null").catch(() => null);
  if (sending && sending.written > 0) {
    console.log(
      `run_in_browser: net-send written=${sending.written} done=${sending.done} most_waiting=${sending.mostWaiting} dropped=${sending.dropped}`,
    );
  }
  // The page's art cache (`web/asset_cache.js`): asset files answered from it, downloaded, stored.
  const cached = await evaluate("window.__retreatAssetCache?.() ?? null").catch(() => null);
  if (cached) {
    console.log(
      `run_in_browser: asset-cache hits=${cached.hits} downloads=${cached.downloads} stored=${cached.stored} unavailable=${cached.unavailable}`,
    );
  }

  devtools.close();
  endBrowser();
  server?.close();

  if (pointerLockFailure) {
    console.error(`run_in_browser: FAIL ${options.script}: ${pointerLockFailure}`);
    process.exit(1);
  }
  if (status.script === "passed") {
    console.log(`run_in_browser: PASS ${options.script}`);
    process.exit(0);
  }
  const reason =
    status.script === "failed"
      ? status.failure
      : status.script === "none"
        ? "the page started without the script (check the URL)"
        : `timed out after ${options.timeoutSeconds} s, status ${JSON.stringify(status)}`;
  console.error(`run_in_browser: FAIL ${options.script}: ${reason}`);
  process.exit(1);
}

main().catch((error) => {
  console.error(`run_in_browser: ${error.stack ?? error}`);
  process.exit(1);
});
