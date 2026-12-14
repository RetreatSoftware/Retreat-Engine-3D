#!/usr/bin/env node
// A networked C++ game end to end (CLAUDE.md "C++ network core"): the sandbox as `--server`, a second native sandbox as
// client and the browser client on the page that server serves, on 127.0.0.1. Each runs its script of
// scripts/verify/cpp_net_game/ in real time; all three must pass. Prints every net-stats line.
// Scenario "join" (the folder itself): sessions and a counter. Scenario "boxes": replicated bodies, a walker and a
// counter; every process prints its bodies (`net-body`) and they must agree within 0.05. Scenario "walkers": two
// characters, a predicted rocket and its explosion; bodies and module values must agree and both walk east.
// Needs the native-debug build and target/web_cpp (`build_web.mjs --cpp web-dev`).
import { spawn, spawnSync } from "node:child_process";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const ROOT = resolve(fileURLToPath(import.meta.url), "..", "..", "..");
const SANDBOX = join(ROOT, "engine", "build", "native-debug", "sandbox", "retreat_sandbox.exe");
const SCRIPTS = "scripts/verify/cpp_net_game";
const SCENARIOS = [
  { name: "join", folder: SCRIPTS, nativeDraws: false, compareBodies: false },
  { name: "boxes", folder: `${SCRIPTS}/boxes`, nativeDraws: true, compareBodies: true },
  { name: "walkers", folder: `${SCRIPTS}/walkers`, nativeDraws: true, compareBodies: true, walkers: ["walker_0", "walker_1"] },
];
const BODY_TOLERANCE = 0.05;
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

/** The bodies a process printed with `net.bodies`, by name. */
function bodiesOf(output) {
  const bodies = new Map();
  for (const match of output.matchAll(/net-body (\S+) (\S+) (\S+) (\S+)/g)) bodies.set(match[1], match.slice(2, 5).map(Number));
  return bodies;
}

/** Every process must list exactly the server's bodies, each within the tolerance. */
function bodyDifferences(results) {
  const [server, ...clients] = results.map((result) => ({ name: result.name, bodies: bodiesOf(result.output) }));
  if (server.bodies.size === 0) return ["the server printed no bodies"];
  const problems = [];
  for (const client of clients) {
    const names = (bodies) => [...bodies.keys()].sort().join(", ");
    if (names(client.bodies) !== names(server.bodies)) {
      problems.push(`${client.name} has [${names(client.bodies)}], the server [${names(server.bodies)}]`);
      continue;
    }
    for (const [name, position] of server.bodies) {
      const apart = Math.hypot(...position.map((value, axis) => value - client.bodies.get(name)[axis]));
      if (apart > BODY_TOLERANCE) problems.push(`${client.name}: \`${name}\` is ${apart.toFixed(4)} from the server`);
    }
  }
  return problems;
}

/** Both characters spawn at x -4 and walk east, the browser's too: tick pacing makes a slow client's inputs count. */
function walkerProblems(results, walkers) {
  const [server, ...clients] = results;
  const states = (output) => JSON.stringify([...output.matchAll(/net-state (.+)/g)].map((match) => match[1].trim()).filter((line) => !line.startsWith("printed ")).sort());
  const problems = clients
    .filter((client) => states(client.output) !== states(server.output))
    .map((client) => `${client.name} has module state ${states(client.output)}, the server ${states(server.output)}`);
  if (states(server.output) === "[]") problems.push("the server printed no module state");
  const bodies = bodiesOf(server.output);
  for (const name of walkers) {
    const x = bodies.get(name)?.[0];
    if (x === undefined || x < -3) problems.push(`${name} did not walk east: x ${x}`);
  }
  return problems;
}

async function runScenario({ name: scenario, folder, nativeDraws, compareBodies, walkers }) {
  const headless = ["--headless", "--no-render", "--real-time", "--commands"];
  const server = start("server", SANDBOX, ["--server", "0", "--serve-web", "target/web_cpp", "--web-port", "0", ...headless, `${folder}/server.cmds`]);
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
  console.log(`cpp_net_game: ${scenario}: browser page ${page}`);
  const browser = start("browser client", process.execPath, ["scripts/web/run_in_browser.mjs", `${folder}/client_browser.cmds`, "--url", page, "--query", "real_time=1", "--snapshot-dir", "target/snapshots/web_cpp_net"]);
  const drawing = nativeDraws ? headless.filter((flag) => flag !== "--no-render") : headless;
  const native = start("native client", SANDBOX, ["--connect", url, ...drawing, `${folder}/client_native.cmds`]);

  let failed = false;
  const results = await Promise.all([server.done, native.done, browser.done]);
  for (const result of results) {
    const lines = result.output.split(/\r?\n/).filter((line) => /net-stats|net-body|net server|net client|run_in_browser/.test(line));
    console.log(`cpp_net_game: ${scenario}: ${result.name} exit ${result.code}\n  ${lines.join("\n  ")}`);
    if (result.code !== 0) {
      failed = true;
      console.error(result.output.split(/\r?\n/).slice(-30).join("\n"));
    }
  }
  const differences = compareBodies && !failed ? bodyDifferences(results) : [];
  if (walkers && !failed) differences.push(...walkerProblems(results, walkers));
  differences.forEach((difference) => console.error(`cpp_net_game: ${scenario}: ${difference}`));
  return failed || differences.length > 0;
}

let failed = false;
for (const scenario of SCENARIOS) failed = (await runScenario(scenario)) || failed;
console.log(`cpp_net_game: ${failed ? "FAILED" : "passed"}`);
process.exit(failed ? 1 : 0);
