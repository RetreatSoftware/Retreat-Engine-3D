#!/usr/bin/env node
// Opens the web build of the spike in a headless browser, waits for `window.__spike`, saves the PNG.
//
//   node engine/spikes/render/web/shot.mjs <build dir> <out.png> [--query gpu=webgl2&instances=100]
//        [--renderer gpu|swiftshader] [--no-webgpu-adapter]
//
// --no-webgpu-adapter makes `navigator.gpu.requestAdapter` answer null, to prove the fallback.
import { createServer } from "node:http";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { extname, join, resolve } from "node:path";

import { spawn } from "node:child_process";

import { connectDevtools, findBrowser } from "../../../../scripts/web/browser_launch.mjs";
import { createBrowserProfile, removeBrowserProfile } from "../../../../scripts/web/browser_profiles.mjs";

// Its own launcher: SwiftShader needs flags for a WebGPU adapter, and closing the browser through
// DevTools (not a tree kill) ends every Chrome process, so the profile can be deleted.
// The two software paths do not combine: forcing ANGLE onto SwiftShader takes the WebGPU adapter
// away (measured, Chrome on Windows).
const SOFTWARE_WEBGPU = ["--enable-unsafe-webgpu", "--use-webgpu-adapter=swiftshader"];
const SOFTWARE_WEBGL = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader"];

const [buildDir, outFile, ...rest] = process.argv.slice(2);
if (!buildDir || !outFile) {
  console.error("usage: shot.mjs <build dir> <out.png> [--query <q>] [--renderer gpu|swiftshader] [--no-webgpu-adapter]");
  process.exit(2);
}
const option = (name) => (rest.includes(name) ? rest[rest.indexOf(name) + 1] : undefined);
const TYPES = { ".html": "text/html", ".js": "text/javascript", ".wasm": "application/wasm" };
const root = resolve(buildDir);

const server = createServer((request, response) => {
  const path = new URL(request.url, "http://x").pathname.slice(1) || "index.html";
  const file = join(root, path);
  if (!file.startsWith(root) || !existsSync(file)) return response.writeHead(404).end();
  response.writeHead(200, { "content-type": TYPES[extname(file)] ?? "application/octet-stream" });
  response.end(readFileSync(file));
});
await new Promise((done) => server.listen(0, "127.0.0.1", done));

const renderer = option("--renderer") ?? "gpu";
if (renderer !== "gpu" && renderer !== "swiftshader") {
  console.error("spike: --renderer is gpu or swiftshader");
  process.exit(2);
}
const usesWebgl2 = (option("--query") ?? "").includes("gpu=webgl2") || rest.includes("--no-webgpu-adapter");
const software = usesWebgl2 ? SOFTWARE_WEBGL : SOFTWARE_WEBGPU;
const profile = createBrowserProfile();
const browser = spawn(
  findBrowser(),
  ["--headless=new", "--remote-debugging-port=0", `--user-data-dir=${profile}`, ...(renderer === "gpu" ? [] : software),
    "--window-size=1280,720", "--no-first-run", "--no-default-browser-check", "about:blank"],
  { windowsHide: true },
);
const exited = new Promise((done) => browser.on("exit", done));
let devtools = null;
let result = null;
try {
  const devtoolsUrl = await new Promise((done, failed) => {
    let output = "";
    browser.stderr.on("data", (chunk) => {
      output += chunk;
      const match = output.match(/DevTools listening on (ws:\/\/\S+)/);
      if (match) done(match[1]);
    });
    exited.then((code) => failed(new Error(`browser exited (${code}):\n${output}`)));
  });
  devtools = await connectDevtools(devtoolsUrl);
  const url = `http://127.0.0.1:${server.address().port}/?${option("--query") ?? ""}`;
  const { targetId } = await devtools.call("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await devtools.call("Target.attachToTarget", { targetId, flatten: true });
  devtools.onEvent((message) => {
    if (message.sessionId !== sessionId) return;
    if (message.method === "Runtime.consoleAPICalled") {
      console.log(`[page] ${message.params.args.map((a) => a.value ?? a.description ?? "").join(" ")}`);
    }
    if (message.method === "Runtime.exceptionThrown") {
      console.log(`[page] EXCEPTION ${message.params.exceptionDetails.exception?.description}`);
    }
  });
  await devtools.call("Runtime.enable", {}, sessionId);
  if (rest.includes("--no-webgpu-adapter")) {
    await devtools.call("Page.enable", {}, sessionId);
    await devtools.call(
      "Page.addScriptToEvaluateOnNewDocument",
      { source: "if (navigator.gpu) navigator.gpu.requestAdapter = async () => null;" },
      sessionId,
    );
  }
  await devtools.call("Page.navigate", { url }, sessionId);

  const deadline = Date.now() + 120_000;
  while (Date.now() < deadline && !result?.done) {
    await new Promise((done) => setTimeout(done, 250));
    const { result: value } = await devtools.call(
      "Runtime.evaluate",
      { expression: "window.__spike ?? null", returnByValue: true },
      sessionId,
    );
    result = value?.value;
  }
  // What the canvas itself shows (the presented frame, not the readback).
  const screen = result?.done && !result.error ? await devtools.call("Page.captureScreenshot", { format: "png" }, sessionId) : null;
  if (screen) writeFileSync(outFile.replace(/\.png$/, "_canvas.png"), Buffer.from(screen.data, "base64"));
} finally {
  if (devtools) await devtools.call("Browser.close").catch(() => {});
  else browser.kill();
  await exited;
  devtools?.close();
  removeBrowserProfile(profile);
  server.close();
}

if (!result?.done || result.error || !result.png) {
  console.error(`spike: FAIL ${url}: ${result?.error || "no result"}`);
  process.exit(1);
}
writeFileSync(outFile, Buffer.from(result.png.split(",")[1], "base64"));
console.log(
  `spike: backend=${result.backend} adapter=${result.adapter} startup_ms=${result.startup_ms.toFixed(0)} ` +
    `frame_ms=${result.frame_ms.toFixed(3)} png=${resolve(outFile)}`,
);
process.exit(0);
