#!/usr/bin/env node
// Runs a command that starts a browser (the wasm-bindgen test runner through chromedriver) while
// holding one slot of the PC's browser limit (`browser_slots.mjs`: at most five browsers at once),
// and frees it when the command ends. Exits with the command's code.
//
//   node scripts/web/with_browser_slot.mjs <label> -- <command> [arguments...]
//
// Waits for a free slot for at most RETREAT_BROWSER_SLOT_WAIT seconds (default 1800).

import { spawn, spawnSync } from "node:child_process";

import { acquireBrowserSlot } from "./browser_slots.mjs";

const separator = process.argv.indexOf("--");
const label = process.argv[2];
if (!label || separator < 0 || separator + 1 >= process.argv.length) {
  console.error("usage: node scripts/web/with_browser_slot.mjs <label> -- <command> [arguments...]");
  process.exit(2);
}
const [command, ...args] = process.argv.slice(separator + 1);
const waitSeconds = Number(process.env.RETREAT_BROWSER_SLOT_WAIT ?? 1800);

const slot = await acquireBrowserSlot({ script: label, timeoutMs: waitSeconds * 1000 }).catch((error) => {
  console.error(`with_browser_slot: ${error.message}`);
  process.exit(1);
});
const child = spawn(command, args, { stdio: "inherit" });
slot.setBrowser(child.pid);

// The command and everything it started end with this script (on Windows only a tree kill does).
const endChild = () => {
  if (child.exitCode === null && child.signalCode === null) {
    if (process.platform === "win32") spawnSync("taskkill", ["/PID", String(child.pid), "/T", "/F"], { stdio: "ignore" });
    else child.kill("SIGKILL");
  }
  slot.release();
};
process.on("exit", endChild);
for (const signal of ["SIGINT", "SIGTERM", "SIGHUP", "SIGBREAK"]) {
  process.on(signal, () => process.exit(1));
}
child.on("exit", (code) => process.exit(code ?? 1));
