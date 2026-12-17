#!/usr/bin/env node
// A networked C++ game end to end (CLAUDE.md "C++ network core"): an app as `--server` and its clients, native or the
// browser client on the page that server serves, on 127.0.0.1. Each runs its script in real time; all must pass.
// Prints every net-stats line.
//   node <engine>/scripts/verify/cpp_net_game.mjs [--app <exe>] [--web-dir <page folder>] [--scenarios <file.json>] [--only <scenario name>]
// Script and snapshot paths are relative to the current directory, so another repository runs its own scenarios with its
// own app. Defaults: the Engine Sandbox, target/web_cpp and the engine's scenarios below (run from the engine's root).
// A scenario: {name, server (its script), clients: [{kind: "native"|"browser"|"bots", script, draws, count, first}]
// (bots: one `--bots <count> --bot-first <first>` process, every bot of which must pass), compareBodies,
// walkers: [body names that must have walked east], moved: {bodies, spawnZ, atLeast, idleBelow} (exactly one of the
// bodies moved forward, -z, the others stayed)}. The defaults are "join" (sessions and a counter), "boxes" (replicated
// bodies, a walker and a counter; every process prints its bodies with `net.bodies` and they agree within 0.05),
// "walkers" (two characters, a predicted rocket and its explosion) and "bots" (two processes of 16 `--bots`).
// Needs the app built and the page built (`build_web.mjs --cpp web-dev`, `--build-dir` for another app).
import { spawn, spawnSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const ENGINE = resolve(fileURLToPath(import.meta.url), "..", "..", "..");
const option = (name, fallback) => {
  const index = process.argv.indexOf(name);
  return index < 0 ? fallback : process.argv[index + 1];
};
const APP = resolve(option("--app", join(ENGINE, "engine", "build", "native-debug", "sandbox", "retreat_sandbox.exe")));
const WEB_DIR = option("--web-dir", "target/web_cpp");
const SCRIPTS = "scripts/verify/cpp_net_game";
/** The engine's shape: one native client and the browser client, each with its script in the scenario's folder. */
const engineScenario = (name, folder, draws, extra = {}) => ({
  name,
  server: `${folder}/server.cmds`,
  clients: [
    { kind: "browser", script: `${folder}/client_browser.cmds` },
    { kind: "native", script: `${folder}/client_native.cmds`, draws },
  ],
  ...extra,
});
const DEFAULT_SCENARIOS = [
  engineScenario("join", SCRIPTS, false),
  engineScenario("boxes", `${SCRIPTS}/boxes`, true, { compareBodies: true }),
  engineScenario("walkers", `${SCRIPTS}/walkers`, true, { compareBodies: true, walkers: ["walker_0", "walker_1"] }),
  {
    name: "bots",
    server: `${SCRIPTS}/bots/server.cmds`,
    clients: [1, 17].map((first) => ({ kind: "bots", script: `${SCRIPTS}/bots/bot.cmds`, count: 16, first })),
  },
];
const file = option("--scenarios", null);
const only = option("--only", null);
const SCENARIOS = (file === null ? DEFAULT_SCENARIOS : JSON.parse(readFileSync(file, "utf8"))).filter((scenario) => only === null || scenario.name === only);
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
  const child = spawn(command, args, { windowsHide: true });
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

/** Exactly one of the bodies moved forward (-z) from its spawn, the others stayed. */
function movedProblems(results, { bodies, spawnZ, atLeast, idleBelow }) {
  return results.flatMap((result) => {
    const found = bodiesOf(result.output);
    const moves = bodies.map((name) => [name, spawnZ - (found.get(name)?.[2] ?? NaN)]);
    const movers = moves.filter(([, delta]) => delta > atLeast).length;
    const idle = moves.filter(([, delta]) => Math.abs(delta) < idleBelow).length;
    if (movers === 1 && idle === bodies.length - 1) return [];
    return [`${result.name}: expected one body moved more than ${atLeast} forward and the others idle, got ${JSON.stringify(moves)}`];
  });
}

async function runScenario({ name: scenario, server: serverScript, clients, compareBodies, walkers, moved }) {
  const headless = ["--headless", "--no-render", "--real-time", "--commands"];
  const server = start("server", APP, ["--server", "0", "--serve-web", WEB_DIR, "--web-port", "0", ...headless, serverScript]);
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
  console.log(`cpp_net_game: ${scenario}: server page ${page}`);
  const started = clients.map((client, index) => {
    const name = `${client.kind} client ${index + 1}`;
    if (client.kind === "browser") {
      return start(name, process.execPath, [join(ENGINE, "scripts", "web", "run_in_browser.mjs"), client.script, "--url", page, "--query", "real_time=1", "--snapshot-dir", "target/snapshots/web_cpp_net"]);
    }
    if (client.kind === "bots") {
      return start(name, APP, ["--connect", url, "--bots", String(client.count), "--bot-first", String(client.first), "--commands", client.script]);
    }
    const flags = client.draws ? headless.filter((flag) => flag !== "--no-render") : headless;
    return start(name, APP, ["--connect", url, ...flags, client.script]);
  });

  let failed = false;
  const results = await Promise.all([server.done, ...started.map((child) => child.done)]);
  for (const result of results) {
    const lines = result.output.split(/\r?\n/).filter((line) => /net-stats|net-send-inputs|net-body|net server|net client|net-tick-time|retreat-bots|run_in_browser/.test(line));
    console.log(`cpp_net_game: ${scenario}: ${result.name} exit ${result.code}\n  ${lines.join("\n  ")}`);
    const bots = clients[results.indexOf(result) - 1];
    const missing = bots?.kind === "bots" && !result.output.includes(`retreat-bots: ${bots.count} of ${bots.count} bots passed`);
    if (result.code !== 0 || missing) {
      failed = true;
      console.error(result.output.split(/\r?\n/).slice(-30).join("\n"));
    }
  }
  const differences = compareBodies && !failed ? bodyDifferences(results) : [];
  if (walkers && !failed) differences.push(...walkerProblems(results, walkers));
  if (moved && !failed) differences.push(...movedProblems(results, moved));
  differences.forEach((difference) => console.error(`cpp_net_game: ${scenario}: ${difference}`));
  return failed || differences.length > 0;
}

let failed = false;
for (const scenario of SCENARIOS) failed = (await runScenario(scenario)) || failed;
console.log(`cpp_net_game: ${failed ? "FAILED" : "passed"}`);
process.exit(failed ? 1 : 0);
