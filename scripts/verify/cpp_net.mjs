#!/usr/bin/env node
// The C++ network transport between real processes (CLAUDE.md "C++ network transport"): a native probe server, native
// clients and the browser client, on 127.0.0.1 and this PC's LAN address, under loss and an outage, and 32 clients.
// Needs the native-debug and web-dev builds. Prints every number; exits 1 when a bound is broken.
//   node scripts/verify/cpp_net.mjs [clean] [browser] [loss] [outage] [load]     (all when none)
import { spawn } from "node:child_process";
import { copyFileSync, mkdirSync } from "node:fs";
import { networkInterfaces } from "node:os";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { endBrowser, findBrowser, startBrowserWithRenderer } from "../web/browser_launch.mjs";
import { startProxy } from "./net_proxy.mjs";

const ROOT = resolve(fileURLToPath(import.meta.url), "..", "..", "..");
const PROBE = join(ROOT, "engine", "build", "native-debug", "retreat_engine_net", "retreat_engine_net_probe.exe");
const WEB_BUILD = join(ROOT, "engine", "build", "web-dev", "retreat_engine_net");
const WEB_ROOT = join(ROOT, "target", "web_net");
const LAN = process.env.RETREAT_LAN_ADDRESS
  ?? Object.values(networkInterfaces()).flat().find((entry) => entry.family === "IPv4" && !entry.internal && /^(192\.168|10)\./.test(entry.address))?.address;
const selected = process.argv.slice(2);
const wants = (name) => selected.length === 0 || selected.includes(name);
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const failures = [];
const children = new Set();
process.on("exit", () => children.forEach((child) => child.kill()));

mkdirSync(WEB_ROOT, { recursive: true });
copyFileSync(join(ROOT, "engine", "retreat_engine_net", "probe", "index.html"), join(WEB_ROOT, "index.html"));
for (const file of ["retreat_engine_net_probe.js", "retreat_engine_net_probe.wasm"]) copyFileSync(join(WEB_BUILD, file), join(WEB_ROOT, file));

function run(args) {
  const child = spawn(PROBE, args.map(String), { windowsHide: true });
  children.add(child);
  child.on("exit", () => children.delete(child));
  child.output = "";
  child.stdout.on("data", (chunk) => (child.output += chunk));
  child.stderr.on("data", (chunk) => (child.output += chunk));
  return child;
}

/** A server bound to `bind` (empty: every interface), resolved once it listens. */
async function startServer(bind) {
  const server = run(["server", "--web", WEB_ROOT, "--bind", bind]);
  for (let attempt = 0; attempt < 200; attempt += 1) {
    const match = server.output.match(/probe server: http (\d+) udp (\d+)/);
    if (match) return { process: server, port: Number(match[1]) };
    await sleep(50);
  }
  throw new Error(`the probe server did not start:\n${server.output}`);
}

function nativeClient(url, options = []) {
  const child = run(["client", "--url", url, ...options]);
  return new Promise((done) => child.on("exit", () => done(child.output.trim())));
}

async function browserClient(url, seconds) {
  const { devtools } = await startBrowserWithRenderer(findBrowser(), { size: "640,480", renderer: "auto" }, "cpp_net");
  try {
    const { targetId } = await devtools.call("Target.createTarget", { url: "about:blank" });
    const { sessionId } = await devtools.call("Target.attachToTarget", { targetId, flatten: true });
    await devtools.call("Page.navigate", { url }, sessionId);
    await devtools.call("Runtime.enable", {}, sessionId);
    if (process.env.CPP_NET_DEBUG) {
      await sleep(5000);
      const state = await devtools.call("Runtime.evaluate", { expression: "JSON.stringify({done: globalThis.__probeDone, lines: globalThis.__lines, scripts: document.scripts.length, rtc: [...(globalThis.__retreatRtc?.links.values() ?? [])].map(l => ({state: l.state, reason: l.reason, opened: l.opened, q: l.queue.length})), text: document.body?.innerText.slice(0, 500), module: typeof Module, run: Module?.calledRun})", returnByValue: true }, sessionId);
      console.log("DEBUG", state.result?.value);
    }
    const evaluate = async (expression) => (await devtools.call("Runtime.evaluate", { expression, returnByValue: true }, sessionId)).result?.value;
    const deadline = performance.now() + (seconds + 40) * 1000;
    while (performance.now() < deadline && !(await evaluate("globalThis.__probeDone === true"))) await sleep(250);
    return String(await evaluate("(globalThis.__lines ?? []).join('\\n')"));
  } finally {
    devtools.close();
    endBrowser();
  }
}

/** The report lines as numbers; NaN where a line is missing, so every bound on it fails. */
function parse(report) {
  const number = (pattern) => Number(report.match(pattern)?.[1] ?? NaN);
  const channel = (name) => ({
    sent: number(new RegExp(`^${name} sent=(\\d+)`, "m")),
    received: number(new RegExp(`^${name} sent=\\d+ received=(\\d+)`, "m")),
    lost: number(new RegExp(`^${name} .*lost=([\\d.]+)%`, "m")),
    p95: number(new RegExp(`^${name} .*p95=([\\d.-]+)`, "m")),
    skipped: number(new RegExp(`^${name} .*skipped=(\\d+)`, "m")),
  });
  return {
    connected: number(/^connected (\d+) of/m),
    unreliable: channel("unreliable"),
    reliable: channel("reliable"),
    silence: number(/silence_ms=(\d+)/),
    freshAfter: number(/fresh_after_ms=(-?\d+)/),
    error: /^error:/m.test(report),
  };
}

/** Prints the report and records every bound of `bounds` that does not hold. */
function check(label, report, bounds) {
  console.log(`-- ${label}\n${report}`);
  const numbers = parse(report);
  for (const [bound, holds] of Object.entries(bounds)) {
    if (!holds(numbers)) failures.push(`${label}: ${bound}`);
  }
}

const connectedAll = (count) => ({
  [`${count} client(s) connected`]: (n) => n.connected === count,
  "no connection error": (n) => !n.error,
  "every reliable message came back": (n) => n.reliable.sent > 0 && n.reliable.received === n.reliable.sent,
});
const clean = (count) => ({
  ...connectedAll(count),
  "under 5% of unreliable sends skipped": (n) => n.unreliable.skipped <= 0.05 * n.unreliable.sent,
  "under 1% of unreliable messages lost": (n) => n.unreliable.lost < 1,
  "unreliable p95 under 100 ms": (n) => n.unreliable.p95 >= 0 && n.unreliable.p95 < 100,
});

async function section(name, body) {
  if (!wants(name)) return;
  console.log(`\n== ${name}`);
  await body();
}

const addresses = [["127.0.0.1", "127.0.0.1"], ...(LAN ? [["LAN", LAN]] : [])];
if (!LAN) console.log("no LAN IPv4 address (set RETREAT_LAN_ADDRESS): the LAN checks are skipped");
// The loss, outage and load checks run over the LAN address when there is one, as a player would.
const [, far] = addresses.at(-1);

for (const [name, address] of addresses) {
  const bind = name === "LAN" ? "" : address;
  if (!wants("clean") && !wants("browser")) break;
  const server = await startServer(bind);
  const url = `http://${address}:${server.port}`;
  await section("clean", async () => check(`native client, ${name}`, await nativeClient(url, ["--seconds", 5]), clean(1)));
  await section("browser", async () => check(`browser client, ${name}`, await browserClient(`${url}/?seconds=5`, 5), clean(1)));
  server.process.kill();
}

const server = await startServer("");
// The engine's real rate (spike N): 1100 B at 64/s, a little control, 50 ms round trip.
const viaProxy = (options) => startProxy({ address: far, serverHttpPort: server.port, delayMs: 25, ...options });

await section("loss", async () => {
  const bounds = {
    3: { "unreliable p95 under 400 ms": (n) => n.unreliable.p95 < 400, "under 15% unreliable lost": (n) => n.unreliable.lost < 15 },
    10: { "under 45% unreliable lost": (n) => n.unreliable.lost < 45 },
  };
  for (const percent of [3, 10]) {
    for (const [kind, client] of [
      ["native", (url) => nativeClient(url, ["--seconds", 20])],
      ["browser", (url) => browserClient(`${url}/?seconds=20`, 20)],
    ]) {
      const proxy = await viaProxy({ lossPercent: percent });
      check(`${kind} client, loss ${percent}% each way`, await client(`http://${far}:${proxy.httpPort}`), { ...connectedAll(1), ...bounds[percent] });
      console.log(`proxy forwarded=${proxy.counts.forwarded} dropped=${proxy.counts.dropped}`);
      proxy.close();
    }
  }
});

await section("outage", async () => {
  let dead = false;
  const proxy = await viaProxy({ blackhole: () => dead });
  const running = nativeClient(`http://${far}:${proxy.httpPort}`, ["--seconds", 34]);
  await sleep(6000);
  dead = true;
  await sleep(20_000);
  dead = false;
  check("native client, network gone for 20 s", await running, {
    ...connectedAll(1),
    "silent for the outage and at most 3 s more": (n) => n.silence > 19_000 && n.silence < 23_000,
    "fresh state within 3 s of the network returning": (n) => n.freshAfter >= 0 && n.freshAfter < 3000,
  });
  proxy.close();
});

await section("load", async () => {
  check("32 clients on one server", await nativeClient(`http://${far}:${server.port}`, ["--count", 32, "--seconds", 20]), clean(32));
});

await sleep(500);
console.log(`\n== server\n${server.process.output.trim().split("\n").slice(-12).join("\n")}`);
server.process.kill();

if (failures.length > 0) {
  console.error(`\ncpp_net FAILED:\n${failures.join("\n")}`);
  process.exit(1);
}
console.log("\ncpp_net passed");
process.exit(0);
