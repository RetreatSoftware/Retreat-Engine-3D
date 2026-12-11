#!/usr/bin/env node
// Runs the spike's measurements (after `node engine/spikes/net/spike.mjs`) on this PC over its LAN address and prints the numbers.
//   node engine/spikes/net/run.mjs [native] [browser] [loss] [reconnect] [load] [secure]   (all when none)
import { spawn, execFileSync } from "node:child_process";
import { copyFileSync, mkdirSync, statSync } from "node:fs";
import { networkInterfaces } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

import { endBrowser, findBrowser, startBrowserWithRenderer } from "../../../scripts/web/browser_launch.mjs";
import { startProxy } from "./proxy.mjs";

const here = dirname(fileURLToPath(import.meta.url));
const native = join(here, "build", "native");
const web = join(here, "build", "web_root");
const HTTP = 8480;
const UDP = 8481;
const HTTPS = 8483;
const LAN = process.env.SPIKE_ADDRESS
  ?? Object.values(networkInterfaces()).flat().find((entry) => entry.family === "IPv4" && !entry.internal && /^(192\.168|10)\./.test(entry.address))?.address;
if (!LAN) throw new Error("no LAN IPv4 address; set SPIKE_ADDRESS");
const selected = process.argv.slice(2);
const wants = (name) => selected.length === 0 || selected.includes(name);
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const now = () => performance.now();

mkdirSync(web, { recursive: true });
copyFileSync(join(here, "web", "index.html"), join(web, "index.html"));
for (const file of ["spike_web.js", "spike_web.wasm"]) copyFileSync(join(here, "build", "web", file), join(web, file));
const certificate = join(here, "build", "cert.pem");
const key = join(here, "build", "key.pem");
execFileSync("openssl", ["req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
  "-keyout", key, "-out", certificate, "-days", "14", "-subj", "/CN=retreat-spike", "-addext", `subjectAltName=IP:${LAN}`], { stdio: "ignore", windowsHide: true });

const server = spawn(join(native, "spike_server.exe"), ["--http", HTTP, "--udp", UDP, "--web", web, "--https", HTTPS, "--cert", certificate, "--key", key].map(String), { windowsHide: true });
let serverLog = "";
server.stdout.on("data", (chunk) => (serverLog += chunk));
server.stderr.on("data", (chunk) => (serverLog += chunk));
process.on("exit", () => server.kill());
await sleep(1000);

const stats = async () => (await fetch(`http://${LAN}:${HTTP}/stats`)).text();
/** The server's lines added since `from`. */
const serverSince = (from) => serverLog.slice(from).trim();

function client(args, address = `${LAN}:${HTTP}`) {
  return new Promise((done) => {
    const child = spawn(join(native, "spike_client.exe"), ["--server", address, ...args.map(String)], { windowsHide: true });
    let output = "";
    child.stdout.on("data", (chunk) => (output += chunk));
    child.stderr.on("data", (chunk) => (output += chunk));
    child.on("exit", (code) => done(`${output.trim()}${code ? `\nclient exit ${code}` : ""}`));
  });
}

async function browser(url, seconds) {
  const { devtools } = await startBrowserWithRenderer(findBrowser(), { size: "640,480", renderer: "auto" }, "spike");
  const { targetId } = await devtools.call("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await devtools.call("Target.attachToTarget", { targetId, flatten: true });
  await devtools.call("Page.navigate", { url }, sessionId);
  const evaluate = async (expression) => (await devtools.call("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true }, sessionId)).result?.value;
  // Like a player: click through the certificate warning (Advanced, Proceed) until the page is there.
  for (let attempt = 0; attempt < 20 && !(await evaluate("!!document.getElementById('log')")); attempt += 1) {
    await sleep(500);
    await evaluate("document.getElementById('details-button')?.click(); document.getElementById('proceed-link')?.click()");
  }
  const deadline = now() + (seconds + 20) * 1000;
  while (now() < deadline && !(await evaluate("globalThis.__spikeDone === true"))) await sleep(250);
  const report = await evaluate("(globalThis.__lines ?? []).join('\\n')");
  return { report, evaluate, devtools, close: () => { devtools.close(); endBrowser(); } };
}

async function section(name, run) {
  if (!wants(name)) return;
  console.log(`\n== ${name}`);
  await run();
}

console.log(`address ${LAN}`);
for (const file of ["native/spike_server.exe", "native/spike_client.exe", "web/spike_web.wasm", "web/spike_web.js"]) {
  console.log(`size ${file} ${statSync(join(here, "build", file)).size} bytes`);
}

await section("native", async () => {
  console.log("-- loopback 1100 B");
  console.log(await client(["--seconds", 10], `127.0.0.1:${HTTP}`));
  console.log("-- LAN address 1100 B");
  console.log(await client(["--seconds", 10]));
  console.log("-- LAN address state 2000 B, control 2000 B");
  console.log(await client(["--seconds", 10, "--state", 2000, "--control", 2000]));
});

await section("browser", async () => {
  for (const [name, url] of [
    ["plain http, LAN address", `http://${LAN}:${HTTP}/?seconds=10`],
    ["self-signed https, LAN address", `https://${LAN}:${HTTPS}/?seconds=10`],
    ["plain http, 2000 B", `http://${LAN}:${HTTP}/?seconds=10&state=2000&control=2000`],
  ]) {
    const page = await browser(url, 10);
    console.log(`-- ${name}\n${page.report}`);
    const closing = serverLog.length;
    page.close();
    await sleep(1500);
    console.log(`server: ${serverSince(closing)}`);
  }
});

await section("secure", async () => {
  const features = "JSON.stringify({ secure: isSecureContext, rtc: typeof RTCPeerConnection, webgpu: !!navigator.gpu, caches: typeof caches })";
  const plain = await browser(`http://${LAN}:${HTTP}/?seconds=1`, 1);
  console.log(`plain http page: ${await plain.evaluate(features)}`);
  plain.close();
  const secured = await browser(`https://${LAN}:${HTTPS}/?seconds=1`, 1);
  console.log(`https page: ${await secured.evaluate(features)}`);
  console.log(`https page -> http signaling: ${await secured.evaluate(`fetch("http://${LAN}:${HTTP}/stats").then(r => r.text()).catch(e => "blocked: " + e.message)`)}`);
  secured.close();
});

await section("loss", async () => {
  // The engine's real rate: about 70 KB/s of state, little control.
  const real = ["--seconds", 20, "--control", 200, "--control-rate", 4];
  for (const [lossPercent, burstPackets, delayMs] of [[0, 1, 25], [1, 1, 25], [3, 1, 25], [10, 1, 25], [2, 4, 25], [5, 4, 25]]) {
    const proxy = await startProxy({ address: LAN, httpPort: 8490, udpPort: 8491, serverHttpPort: HTTP, lossPercent, burstPackets, delayMs });
    const label = `loss ${lossPercent}% in runs of ${burstPackets}, ${delayMs} ms each way`;
    console.log(`-- ${label}, native`);
    console.log(await client(real, `${LAN}:8490`));
    console.log(`-- ${label}, native, 1100 B each way on both channels`);
    console.log(await client(["--seconds", 20], `${LAN}:8490`));
    const page = await browser(`http://${LAN}:${HTTP}/?seconds=20&control=200&server=http://${LAN}:8490`, 20);
    console.log(`-- ${label}, browser (control 200 B at 64/s)\n${page.report}`);
    page.close();
    console.log(`proxy forwarded=${proxy.counts.forwarded} dropped=${proxy.counts.dropped}`);
    proxy.close();
  }
});

await section("reconnect", async () => {
  let from = serverLog.length;
  console.log("-- clean close (native)");
  console.log(await client(["--seconds", 2]));
  await sleep(1500);
  console.log(`server: ${serverSince(from)}`);
  from = serverLog.length;
  console.log("-- process killed without close, then a new client at once");
  console.log(await client(["--seconds", 2, "--end", "abrupt"]));
  console.log(await client(["--seconds", 2]));
  await sleep(45_000);
  console.log(`server: ${serverSince(from)}`);
  from = serverLog.length;
  for (const seconds of [3, 8, 20]) {
    console.log(`-- network gone for ${seconds} s, then back`);
    let dead = false;
    const proxy = await startProxy({ address: LAN, httpPort: 8490, udpPort: 8491, serverHttpPort: HTTP, blackhole: () => dead });
    const running = client(["--seconds", seconds + 14], `${LAN}:8490`);
    await sleep(6000);
    dead = true;
    await sleep(seconds * 1000);
    dead = false;
    console.log(await running);
    proxy.close();
  }
});

await section("load", async () => {
  const before = await stats();
  console.log(`before: ${before}`);
  const started = now();
  const running = client(["--count", 32, "--seconds", 20]);
  await sleep(15_000);
  console.log(`during: ${await stats()}`);
  console.log(execFileSync("tasklist", ["/FI", `PID eq ${server.pid}`, "/FO", "CSV", "/NH"], { encoding: "utf8", windowsHide: true }).trim());
  console.log(await running);
  console.log(`after ${((now() - started) / 1000).toFixed(1)} s: ${await stats()}`);
});

await fetch(`http://${LAN}:${HTTP}/quit`, { method: "POST" }).catch(() => {});
await sleep(500);
process.exit(0);
