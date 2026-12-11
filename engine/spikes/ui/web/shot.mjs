#!/usr/bin/env node
// Drives the web build in a headless browser with real mouse and keyboard events (DevTools `Input`),
// checks what they did, saves what the canvas shows and measures the frame time.
//
//   node engine/spikes/ui/web/shot.mjs <build dir> <out dir> [--gpu webgpu|webgl2] [--renderer swiftshader]
import { spawn } from "node:child_process";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { extname, join, resolve } from "node:path";

import { connectDevtools, findBrowser } from "../../../../scripts/web/browser_launch.mjs";
import { createBrowserProfile, removeBrowserProfile } from "../../../../scripts/web/browser_profiles.mjs";

const [buildDir, outDir, ...rest] = process.argv.slice(2);
if (!buildDir || !outDir) {
  console.error("usage: shot.mjs <build dir> <out dir> [--gpu webgpu|webgl2] [--renderer swiftshader]");
  process.exit(2);
}
const option = (name) => (rest.includes(name) ? rest[rest.indexOf(name) + 1] : undefined);
const gpu = option("--gpu") ?? "webgpu";
const software = gpu === "webgl2"
  ? ["--use-angle=swiftshader", "--enable-unsafe-swiftshader"]
  : ["--enable-unsafe-webgpu", "--use-webgpu-adapter=swiftshader"];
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

const profile = createBrowserProfile();
const browser = spawn(
  findBrowser(),
  ["--headless=new", "--remote-debugging-port=0", `--user-data-dir=${profile}`,
    ...(option("--renderer") === "swiftshader" ? software : []),
    "--window-size=1280,720", "--no-first-run", "--no-default-browser-check", "about:blank"],
  { windowsHide: true },
);
const exited = new Promise((done) => browser.on("exit", done));
let devtools = null;
let failed = false;
try {
  const devtoolsUrl = await new Promise((done, reject) => {
    let output = "";
    browser.stderr.on("data", (chunk) => {
      output += chunk;
      const match = output.match(/DevTools listening on (ws:\/\/\S+)/);
      if (match) done(match[1]);
    });
    exited.then((code) => reject(new Error(`browser exited (${code}):\n${output}`)));
  });
  devtools = await connectDevtools(devtoolsUrl);
  const { targetId } = await devtools.call("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await devtools.call("Target.attachToTarget", { targetId, flatten: true });
  const call = (method, params = {}) => devtools.call(method, params, sessionId);
  devtools.onEvent((message) => {
    if (message.sessionId !== sessionId) return;
    if (message.method === "Runtime.consoleAPICalled") {
      console.log(`[page] ${message.params.args.map((a) => a.value ?? a.description ?? "").join(" ")}`);
    }
    if (message.method === "Runtime.exceptionThrown") {
      console.log(`[page] EXCEPTION ${message.params.exceptionDetails.exception?.description}`);
      failed = true;
    }
  });
  const evaluate = async (expression) =>
    (await call("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true })).result?.value;
  const frames = () => evaluate("new Promise(r => requestAnimationFrame(() => requestAnimationFrame(() => r(1))))");
  const until = async (expression, what) => {
    const deadline = Date.now() + 120_000;
    while (Date.now() < deadline) {
      const value = await evaluate(expression);
      if (value) return value;
      await new Promise((done) => setTimeout(done, 100));
    }
    throw new Error(`no ${what}`);
  };
  const screenshot = async (name) => {
    await frames();
    const { data } = await call("Page.captureScreenshot", { format: "png" });
    const file = join(resolve(outDir), `${gpu}_${name}.png`);
    writeFileSync(file, Buffer.from(data, "base64"));
    console.log(`png=${file}`);
  };
  const check = async (line) => {
    const error = await evaluate(`Module.uiRun(${JSON.stringify(line)})`);
    console.log(error ? `FAIL ${line}: ${error}` : `ok   ${line}`);
    failed ||= Boolean(error);
  };
  const center = async (id) => {
    const [x, y] = (await evaluate(`Module.uiElement(${JSON.stringify(id)})`)).split(",").map(Number);
    return { x, y };
  };
  const mouse = async (type, at, buttons) => {
    await call("Input.dispatchMouseEvent", { type, ...at, button: type === "mouseMoved" ? "none" : "left", buttons,
      clickCount: type === "mouseMoved" ? 0 : 1 });
    await frames();
  };
  const click = async (at) => {
    await mouse("mouseMoved", at, 0);
    await mouse("mousePressed", at, 1);
    await mouse("mouseReleased", at, 0);
  };
  const key = async (name, code, virtualKey, text) => {
    const event = { key: name, code, windowsVirtualKeyCode: virtualKey };
    await call("Input.dispatchKeyEvent", { type: "keyDown", ...event, ...(text ? { text } : {}) });
    await call("Input.dispatchKeyEvent", { type: "keyUp", ...event });
    await frames();
  };

  await call("Runtime.enable");
  await call("Page.enable");
  await call("Emulation.setDeviceMetricsOverride", { width: 1280, height: 720, deviceScaleFactor: 1, mobile: false });
  await call("Page.navigate", { url: `http://127.0.0.1:${server.address().port}/?gpu=${gpu}` });
  const backend = await until("window.__ui ?? null", "app");
  const startup = await evaluate("performance.now()");
  console.log(`backend=${backend} startup_ms=${startup.toFixed(0)} ${await evaluate("Module.uiStats()")}`);
  if (backend !== gpu) throw new Error(`wanted ${gpu}, got ${backend}`);
  await frames();
  await screenshot("hud");

  await click(await center("field-login-name"));
  await check("assert.ui_focused login name");
  await key("A", "KeyA", 65, "A");
  await key("d", "KeyD", 68, "d");
  await key("a", "KeyA", 65, "a");
  await check("assert.ui_field login name Ada");
  await screenshot("typed");
  await key("Enter", "Enter", 13, "\r");
  await check('assert.dispatched "game.say \\"Ada\\""');
  await click(await center("button-actions-extract"));
  await check('assert.dispatched "game.use extract"');

  await mouse("mouseMoved", await center("item-bag-sword"), 0);
  await screenshot("tooltip");
  const sword = await center("item-bag-sword");
  const start = { x: sword.x, y: sword.y - 48 };
  const target = await center("cell-chest-0-4");
  await mouse("mouseMoved", start, 0);
  await mouse("mousePressed", start, 1);
  await mouse("mouseMoved", target, 1);
  await key("r", "KeyR", 82, "r");
  await mouse("mouseMoved", target, 1);
  await screenshot("drag");
  await mouse("mouseReleased", target, 0);
  await check("assert.grid_item chest sword 0 4 1");

  for (const dragging of [false, true]) {
    await evaluate(`window.__uiBench = 0; Module.uiBench(${dragging}, 300)`);
    const each = await until("window.__uiBench", "frame time");
    console.log(`${dragging ? "drag" : "still"}_frame_ms=${each.toFixed(3)}`);
  }
  console.log(await evaluate("Module.uiStats()"));
} catch (error) {
  console.error(String(error));
  failed = true;
} finally {
  if (devtools) await devtools.call("Browser.close").catch(() => {});
  else browser.kill();
  await exited;
  devtools?.close();
  removeBrowserProfile(profile);
  server.close();
}
console.log(failed ? "FAILED" : "PASSED");
process.exit(failed ? 1 : 0);
