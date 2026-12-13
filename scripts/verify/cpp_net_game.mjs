#!/usr/bin/env node
// A networked C++ game end to end (CLAUDE.md "C++ network core"): the sandbox as `--server`, a second native sandbox as
// client and the browser client on the page that server serves, on 127.0.0.1. Each runs its script of
// scripts/verify/cpp_net_game/ in real time; all three must pass. Prints every net-stats line.
// Needs the native-debug build and target/web_cpp (`build_web.mjs --cpp web-dev`).
import { spawn, spawnSync } from "node:child_process";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const ROOT = resolve(fileURLToPath(import.meta.url), "..", "..", "..");
const SANDBOX = join(ROOT, "engine", "build", "native-debug", "sandbox", "retreat_sandbox.exe");
const SCRIPTS = "scripts/verify/cpp_net_game";
const TIMEOUT_MS = 180_000;
const children = new Set();
/** The whole tree: killing the browser runner alone leaves its Chrome running on Windows. */
function killTree(child) {
  if (process.platform === "win32") spawnSync("taskkill", ["/PID", String(child.pid), "/T", "/F"], { stdio: "ignore", windowsHide: true });
  else child.kill("SIGKILL");
}
process.on("exit", () => children.forEach(killTree));

function start(name, command, args) {
  const child = spawn(command, args, { cwd: ROOT, windowsHide: true });
  children.add(child);
  child.output = "";
  const collect = (chunk) => (child.output += chunk);
  child.stdout.on("data", collect);
  child.stderr.on("data", collect);
  child.done = new Promise((done) => {
    const timer = setTimeout(() => killTree(child), TIMEOUT_MS);
    child.on("exit", (code) => {
      clearTimeout(timer);
      children.delete(child);
      done({ name, code, output: child.output });
    });
  });
  return child;
}

const headless = ["--headless", "--no-render", "--real-time", "--commands"];
const server = start("server", SANDBOX, ["--server", "0", "--serve-web", "target/web_cpp", "--web-port", "0", ...headless, `${SCRIPTS}/server.cmds`]);
let url = null;
for (let attempt = 0; attempt < 200 && url === null; attempt += 1) {
  url = server.output.match(/signaling (http:\/\/127\.0\.0\.1:\d+)/)?.[1] ?? null;
  if (url === null) await new Promise((done) => setTimeout(done, 50));
}
if (url === null) {
  console.error(`cpp_net_game: the server did not say where it listens:\n${server.output}`);
  process.exit(1);
}
// The browser opens the page over the LAN address when one is named (Windows Firewall blocks an exe nobody allowed).
const lan = process.env.RETREAT_LAN_ADDRESS;
const page = lan ? url.replace("127.0.0.1", lan) : url;
console.log(`cpp_net_game: browser page ${page}`);
const browser = start("browser client", process.execPath, ["scripts/web/run_in_browser.mjs", `${SCRIPTS}/client_browser.cmds`, "--url", page, "--query", "real_time=1"]);
const native = start("native client", SANDBOX, ["--connect", url, ...headless, `${SCRIPTS}/client_native.cmds`]);

let failed = false;
for (const result of await Promise.all([server.done, native.done, browser.done])) {
  const lines = result.output.split(/\r?\n/).filter((line) => /net-stats|net server|net client|run_in_browser/.test(line));
  console.log(`cpp_net_game: ${result.name} exit ${result.code}\n  ${lines.join("\n  ")}`);
  if (result.code !== 0) {
    failed = true;
    console.error(result.output.split(/\r?\n/).slice(-30).join("\n"));
  }
}
console.log(`cpp_net_game: ${failed ? "FAILED" : "passed"}`);
process.exit(failed ? 1 : 0);
