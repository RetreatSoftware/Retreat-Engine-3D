// CPU priority of a gate's process tree (decided 2026-12-09, the user's request: a PC-wide lock made
// sessions wait for each other and is gone; see CLAUDE.md "One check runner").
//
// Why: a timing gate (network scenarios, full loop, load run) plays in real time at 64 Hz, so it only
// needs the CPU when it asks for it, not an empty PC. Every other gate (cargo, native scripts, browser
// checks) is throughput work that is fine when it waits a little. So all non-timing gates run BELOW
// normal priority; the OS scheduler then serves a timing gate's processes first, whichever session
// started it, with no lock and no waiting. A child process inherits its parent's priority class, so
// setting it on the gate's first process covers cargo's rustc, Chrome's tree and the sandbox processes.
//
// Pure rule (`priorityFor`) so a test pins it; `applyGatePriority` is the one place that touches the OS.

import os from "node:os";

/** Which priority a gate of `pool` runs at: "below" for throughput work, "normal" for a timing gate. */
export function priorityFor(pool) {
  return pool === "timing" ? "normal" : "below";
}

/** Sets the priority of process `pid` (and so of the children it starts later). Never throws: a failure only logs. */
export function applyGatePriority(pid, pool, log = () => {}) {
  if (!Number.isInteger(pid)) return;
  // `RETREAT_GATE_PRIORITY=off` leaves every gate at normal priority. `run_checks.test.mjs` sets it: its gates
  // are timing-based sleepers, and on a busy PC a below-normal sleeper starts seconds late and the test misreads that.
  if (process.env.RETREAT_GATE_PRIORITY === "off") return;
  const wanted = priorityFor(pool);
  const value = wanted === "below" ? os.constants.priority.PRIORITY_BELOW_NORMAL : os.constants.priority.PRIORITY_NORMAL;
  try {
    os.setPriority(pid, value);
  } catch (error) {
    log(`could not set the ${wanted} priority of process ${pid}: ${error.message}`);
  }
}
