#!/usr/bin/env node
// Runs the wasm-bindgen tests (crates/retreat_engine/src/platform/wasm_tests.rs) in headless Chrome
// without a chromedriver, and exits 0 when they all pass, 1 otherwise.
//
//   node scripts/web/run_wasm_tests.mjs [--timeout <seconds>] [--renderer auto|gpu|swiftshader]
//
// Why (decided 2026-12-08 with the orchestrator, for the shared check runner): `test_wasm.sh` needs a
// chromedriver matching the installed Chrome, which this PC does not have and which would need
// updating with every Chrome update. Instead this script:
// 1. runs `scripts/web/test_wasm.sh` with `NO_HEADLESS=1` (wasm-bindgen-test-runner builds the tests
//    and serves them as a page instead of driving a browser) on a free port
//    (`WASM_BINDGEN_TEST_ADDRESS=127.0.0.1:0`, so several runs never collide);
// 2. opens that page in headless Chrome through `browser_launch.mjs` (the same launcher as
//    `run_in_browser.mjs`: on the GPU or SwiftShader, its whole process tree ended and its profile
//    deleted on every way out);
// 3. reads the page's `#output` until it holds the runner's `test result: ok` or `FAILED` line, prints
//    the output, then ends the server's process tree.

import { spawn, spawnSync } from "node:child_process";
import { existsSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { endBrowser, findBrowser, startBrowserWithRenderer } from "./browser_launch.mjs";

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), "..", "..");
const POLL_MS = 500;
const DEFAULT_TIMEOUT_SECONDS = 900;

function fail(message) {
  console.error(`run_wasm_tests: FAIL ${message}`);
  process.exit(1);
}

function parseArguments(argv) {
  const options = { timeoutSeconds: DEFAULT_TIMEOUT_SECONDS, renderer: undefined, size: "1280,720" };
  for (let index = 0; index < argv.length; index += 1) {
    if (argv[index] === "--timeout") options.timeoutSeconds = Number(argv[++index]);
    else if (argv[index] === "--renderer") options.renderer = argv[++index];
    else fail(`unknown option ${argv[index]}; usage: run_wasm_tests.mjs [--timeout <seconds>] [--renderer auto|gpu|swiftshader]`);
  }
  if (!(options.timeoutSeconds > 0)) fail("--timeout needs a positive number of seconds");
  return options;
}

/** Git for Windows' bash (never WSL's System32 bash, which cannot see this checkout's tools). */
function bashPath() {
  if (process.platform !== "win32") return "bash";
  const found = ["C:\\Program Files\\Git\\bin\\bash.exe", "C:\\Program Files (x86)\\Git\\bin\\bash.exe"].find(existsSync);
  if (!found) fail("Git for Windows' bash.exe was not found; install Git for Windows");
  return found;
}

let server = null;
function endServer() {
  if (!server || server.exitCode !== null || server.signalCode !== null) return;
  if (process.platform === "win32") spawnSync("taskkill", ["/PID", String(server.pid), "/T", "/F"], { stdio: "ignore" });
  else server.kill("SIGKILL");
}
process.on("exit", endServer);

/** Starts the test server and resolves with its page URL once the runner prints it. */
function startTestServer(deadline) {
  server = spawn(bashPath(), ["scripts/web/test_wasm.sh"], {
    cwd: ROOT,
    env: { ...process.env, NO_HEADLESS: "1", WASM_BINDGEN_TEST_ADDRESS: "127.0.0.1:0" },
  });
  let output = "";
  return new Promise((resolveUrl, rejectUrl) => {
    const collect = (chunk) => {
      output += chunk;
      process.stdout.write(chunk);
      const match = /now available at (http:\/\/\S+)/.exec(output);
      if (match) resolveUrl(match[1]);
    };
    server.stdout.on("data", collect);
    server.stderr.on("data", collect);
    server.on("exit", (code) => rejectUrl(new Error(`the test build or server exited (${code}) before serving the tests; its output is above`)));
    setTimeout(() => rejectUrl(new Error("the tests were not served in time (build still running?)")), deadline - Date.now());
  });
}

async function main() {
  const options = parseArguments(process.argv.slice(2));
  const deadline = Date.now() + options.timeoutSeconds * 1000;
  const url = await startTestServer(deadline);
  console.log(`run_wasm_tests: the tests are served at ${url}`);

  const { devtools } = await startBrowserWithRenderer(findBrowser(), options, "run_wasm_tests");
  const { targetId } = await devtools.call("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await devtools.call("Target.attachToTarget", { targetId, flatten: true });
  await devtools.call("Page.enable", {}, sessionId);
  await devtools.call("Page.navigate", { url }, sessionId);

  let text = "";
  while (Date.now() < deadline) {
    await new Promise((wait) => setTimeout(wait, POLL_MS));
    const { result } = await devtools
      .call("Runtime.evaluate", { expression: "document.getElementById('output')?.textContent ?? ''", returnByValue: true }, sessionId)
      .catch(() => ({ result: { value: "" } }));
    text = result?.value ?? "";
    if (/test result: (ok|FAILED)/.test(text)) break;
  }
  devtools.close();
  endBrowser();
  endServer();
  console.log(text.trim());
  if (/test result: ok/.test(text)) {
    console.log("run_wasm_tests: PASS");
    process.exit(0);
  }
  fail(/test result: FAILED/.test(text) ? "a wasm-bindgen test failed (output above)" : `no test result within ${options.timeoutSeconds} s (output above)`);
}

main().catch((error) => fail(error.message));
