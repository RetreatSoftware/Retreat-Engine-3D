// Starting a headless browser for a check: on the PC's GPU, or SwiftShader when there is none
// (`browser_renderer.mjs`), with a fresh profile, a DevTools Protocol client, and the browser's whole
// process tree ended and its profile deleted on every way out (pass, fail, timeout, an error or a
// signal: `endBrowser`). Shared by `run_in_browser.mjs` (command scripts in the web build) and
// `run_wasm_tests.mjs` (the wasm-bindgen tests, without a chromedriver). One browser per process.

import { spawn, spawnSync } from "node:child_process";
import { existsSync } from "node:fs";
import { basename } from "node:path";

import { createBrowserProfile, removeBrowserProfile, removeStaleBrowserProfiles } from "./browser_profiles.mjs";
import { killProcessesNaming } from "./kill_stragglers.mjs";
import { GPU_FLAGS, RENDERER_PROBE_EXPRESSION, SWIFTSHADER_FLAGS, chooseRenderer, requestedRenderer } from "./browser_renderer.mjs";

// The browser this run started and its profile folder. Both are given back on every way out: pass,
// fail, timeout, an error or a signal (`endBrowser`).
let runningBrowser = null;
let browserProfile = null;

/**
 * Ends the browser and every process it started, then deletes its profile.
 * Synchronous, so it also runs in the `exit` handler. On Windows a tree kill ends most of Chrome's own
 * processes, a sweep by profile name ends the rest, and the profile can be deleted only once they have ended.
 */
export function endBrowser() {
  if (runningBrowser && runningBrowser.exitCode === null && runningBrowser.signalCode === null) {
    if (process.platform === "win32") {
      spawnSync("taskkill", ["/PID", String(runningBrowser.pid), "/T", "/F"], { stdio: "ignore", windowsHide: true });
    } else {
      runningBrowser.kill("SIGKILL");
    }
  }
  // The tree kill misses processes started while it ran (kill_stragglers.mjs).
  if (runningBrowser && browserProfile) killProcessesNaming(basename(browserProfile), basename(runningBrowser.spawnfile));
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

export function findBrowser() {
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
  if (!found) throw new Error("no Chrome/Chromium/Edge found; set RETREAT_BROWSER=<path to the browser binary>");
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
export async function connectDevtools(url) {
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
export async function startBrowserWithRenderer(binary, options, logPrefix = "run_in_browser") {
  const requested = requestedRenderer(options.renderer);
  if (requested !== "swiftshader") {
    const { browser, devtoolsUrl } = await launchBrowser(binary, options.size, GPU_FLAGS);
    const devtools = await connectDevtools(devtoolsUrl);
    const probed = await probeRenderer(devtools);
    const choice = chooseRenderer(requested, probed);
    if (choice.error) throw new Error(choice.error);
    if (choice.use === "gpu") {
      console.log(`${logPrefix}: renderer gpu (${probed})`);
      return { browser, devtools };
    }
    console.log(`${logPrefix}: no GPU in the browser (${probed ?? "no WebGL2"}); starting again on SwiftShader`);
    devtools.close();
    endBrowser();
  }
  const { browser, devtoolsUrl } = await launchBrowser(binary, options.size, SWIFTSHADER_FLAGS);
  const devtools = await connectDevtools(devtoolsUrl);
  console.log(`${logPrefix}: renderer swiftshader (${await probeRenderer(devtools)})`);
  return { browser, devtools };
}

/** The running browser's profile folder (for memory readings), `null` when none runs. */
export function currentBrowserProfile() {
  return browserProfile;
}
