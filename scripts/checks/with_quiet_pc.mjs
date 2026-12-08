#!/usr/bin/env node
// Runs one command while holding the quiet-PC lock (`quiet_pc_lock.mjs`): for a timing check run by
// hand, outside `scripts/verify/all.mjs` (which takes the lock itself for its timing gates).
//
//   node scripts/checks/with_quiet_pc.mjs [--wait <seconds>] -- node scripts/verify/network/run.mjs --browser
//
// Waits (saying who holds the lock) while another timing check runs anywhere on the PC, runs the
// command with its output, releases the lock on every way out, and exits with the command's code.
// A Dungeon-Crawler session runs the engine's copy through the pinned checkout (`engine_checkout.mjs`).

import { spawn, spawnSync } from "node:child_process";

import { HOLDER_ENV, acquireQuietPc } from "./quiet_pc_lock.mjs";

const DEFAULT_WAIT_SECONDS = 3600;

function usage(message) {
  console.error(`with_quiet_pc: ${message}\nusage: node scripts/checks/with_quiet_pc.mjs [--wait <seconds>] -- <command> [args...]`);
  process.exit(2);
}

const argv = process.argv.slice(2);
const separator = argv.indexOf("--");
if (separator < 0 || separator === argv.length - 1) usage("give the command after --");
let waitSeconds = DEFAULT_WAIT_SECONDS;
const options = argv.slice(0, separator);
for (let index = 0; index < options.length; index += 1) {
  if (options[index] === "--wait") waitSeconds = Number(options[++index]);
  else usage(`unknown option ${options[index]}`);
}
if (!(waitSeconds > 0)) usage("--wait needs a positive number of seconds");
const [command, ...args] = argv.slice(separator + 1);
const label = [command, ...args].join(" ");

let lock;
try {
  lock = await acquireQuietPc({ label, timeoutMs: waitSeconds * 1000 });
} catch (error) {
  console.error(error.message);
  process.exit(1);
}
console.log(`with_quiet_pc: holding the quiet-PC lock for ${label}`);
const child = spawn(command === "node" ? process.execPath : command, args, {
  stdio: "inherit",
  env: { ...process.env, [HOLDER_ENV]: String(process.pid) },
});
const endChild = () => {
  if (child.exitCode !== null || child.signalCode !== null) return;
  if (process.platform === "win32") spawnSync("taskkill", ["/PID", String(child.pid), "/T", "/F"], { stdio: "ignore" });
  else child.kill("SIGKILL");
};
process.on("exit", endChild);
for (const signal of ["SIGINT", "SIGTERM", "SIGHUP", "SIGBREAK"]) process.on(signal, () => process.exit(1));
child.on("error", (error) => {
  console.error(`with_quiet_pc: could not start ${command}: ${error.message}`);
  lock.release();
  process.exit(1);
});
child.on("exit", (code) => {
  lock.release();
  console.log(`with_quiet_pc: released the quiet-PC lock (${label} exited ${code})`);
  process.exit(code ?? 1);
});
