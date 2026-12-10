// Lane planning: which gates a run selects and which of them may start now. Pure (no processes, no
// clock), so `lane_plan.test.mjs` checks every rule; `run_checks.mjs` calls it whenever a gate ends.
//
// Rules (one place):
// - A gate starts only when every gate it `needs` passed. A need that failed or was skipped skips it.
// - Two gates that `use` one resource never run at once (Cargo's lock on one target folder).
// - A pool runs at most its size at once (`poolSizes`; a missing size means no limit).
// - `timing` gates (network, full loop, load) start only when every other selected gate has ended,
//   one at a time, in list order. After any failure they are skipped (unless `keepGoing`): a red run
//   cannot be committed, and they are the slowest gates.
// - Among the gates that may start, the one with the longest path of known durations through the gates
//   that need it goes first (the classic critical-path rule): a build that unblocks forty verify
//   scripts starts before a short test, and the longest verify scripts start first so the last wave is
//   short. Durations come from the previous run (`target/checks/durations.json`); unknown ones count
//   as `UNKNOWN_DURATION_SECONDS`.

export const UNKNOWN_DURATION_SECONDS = 30;

/** Whether `name` is selected by a list of names and prefixes (an entry ending in `:` is a prefix). */
export function matchesSelector(name, selectors) {
  return selectors.some((selector) => (selector.endsWith(":") ? name.startsWith(selector) : name === selector));
}

/**
 * The selected gates another selected gate covers (`coveredBy`): `[{ name, reason }]`. The runner skips
 * them and prints the reason; with the covering gate not selected (`--fast`, `--only`) they run.
 */
export function coveredGates(selected) {
  const names = new Set(selected.map((gate) => gate.name));
  return selected
    .filter((gate) => gate.coveredBy && names.has(gate.coveredBy))
    .map((gate) => ({ name: gate.name, reason: `covered by ${gate.coveredBy}, which is in this run` }));
}

/**
 * Risk levels of a finished task (the user's rule, 2026-12-10; how to choose one: root `CLAUDE.md`,
 * "When to run which checks"), lowest first. Only `high` runs the full check.
 */
export const RISK_LEVELS = ["low", "medium", "high"];

/**
 * The gate pools each risk level runs (the one mapping). low: what CI runs (fmt, tool tests, build,
 * tests, clippy, the wasm build); medium: plus the native verify scripts (snapshots); high: every pool,
 * browser checks and timing gates included (the full check).
 */
export const RISK_POOLS = {
  low: ["tool", "cargo"],
  medium: ["tool", "cargo", "native"],
  high: ["tool", "cargo", "native", "browser", "timing"],
};

/**
 * The gates a run executes, in list order.
 * - fast: the gates of mode "fast" or "both", plus the gates named in `verify` (with their needs).
 * - otherwise: the gates of mode "full" or "both" whose pool the `risk` level runs (`RISK_POOLS`;
 *   default "high": all of them).
 * - only: just the named gates (names or `prefix:`), plus everything they need.
 * - skip: removes the named gates (a gate that needs a removed gate is then skipped when run).
 * Throws when a selector matches no gate, so a typo does not silently run nothing.
 */
export function selectGates(gates, { fast = false, verify = [], only = null, skip = [], risk = "high" } = {}) {
  if (!RISK_POOLS[risk]) throw new Error(`risk ${JSON.stringify(risk)} must be one of ${RISK_LEVELS.join(", ")}`);
  const byName = new Map(gates.map((gate) => [gate.name, gate]));
  const requireMatch = (selectors, option) => {
    for (const selector of selectors) {
      if (!gates.some((gate) => matchesSelector(gate.name, [selector]))) {
        throw new Error(`${option} ${selector}: no gate is called that (list them with --list)`);
      }
    }
  };
  requireMatch(verify, "--verify");
  requireMatch(only ?? [], "--only");
  requireMatch(skip, "--skip");
  let chosen;
  if (only) {
    chosen = gates.filter((gate) => matchesSelector(gate.name, only));
  } else if (fast) {
    chosen = gates.filter((gate) => gate.mode !== "full" || matchesSelector(gate.name, verify));
  } else {
    chosen = gates.filter((gate) => gate.mode !== "fast" && RISK_POOLS[risk].includes(gate.pool));
  }
  const names = new Set();
  const add = (gate) => {
    if (names.has(gate.name)) return;
    names.add(gate.name);
    gate.needs.forEach((need) => add(byName.get(need)));
  };
  chosen.forEach(add);
  for (const name of [...names]) if (matchesSelector(name, skip)) names.delete(name);
  return gates.filter((gate) => names.has(gate.name));
}

/** Seconds from each gate to the end of the longest chain of gates that need it, itself included. */
export function criticalPathSeconds(gates, durations) {
  const dependents = new Map(gates.map((gate) => [gate.name, []]));
  for (const gate of gates) for (const need of gate.needs) dependents.get(need)?.push(gate.name);
  const memo = new Map();
  const length = (name) => {
    if (memo.has(name)) return memo.get(name);
    const own = durations[name] ?? UNKNOWN_DURATION_SECONDS;
    const longestAfter = Math.max(0, ...dependents.get(name).map(length));
    memo.set(name, own + longestAfter);
    return own + longestAfter;
  };
  return new Map(gates.map((gate) => [gate.name, length(gate.name)]));
}

/**
 * Gates that can never start: a need failed or was skipped. Returns `[{ name, reason }]`; the
 * runner marks them skipped and calls this again until it returns nothing.
 */
export function blockedGates(gates, states, { keepGoing = false } = {}) {
  const anyFailed = [...states.values()].some((state) => state === "failed");
  const blocked = [];
  for (const gate of gates) {
    if (states.get(gate.name) !== "pending") continue;
    const badNeed = gate.needs.find((need) => ["failed", "skipped"].includes(states.get(need)) || !states.has(need));
    if (badNeed) {
      const why = states.has(badNeed) ? states.get(badNeed) : "not selected";
      blocked.push({ name: gate.name, reason: `needs ${badNeed}, which ${why === "not selected" ? "is not selected" : why}` });
    } else if (gate.pool === "timing" && anyFailed && !keepGoing) {
      blocked.push({ name: gate.name, reason: "an earlier gate failed (timing checks run only on a green run; --keep-going runs them anyway)" });
    }
  }
  return blocked;
}

/**
 * The gates to start now, in start order. `states` maps every selected gate to pending, running,
 * passed, failed or skipped. `poolSizes` maps a pool to how many of its gates may run at once.
 */
export function gatesToStart(gates, states, poolSizes, durations = {}) {
  const running = gates.filter((gate) => states.get(gate.name) === "running");
  const busyResources = new Set(running.flatMap((gate) => gate.uses));
  const poolCounts = new Map();
  for (const gate of running) poolCounts.set(gate.pool, (poolCounts.get(gate.pool) ?? 0) + 1);
  const othersOpen = gates.some((gate) => gate.pool !== "timing" && ["pending", "running"].includes(states.get(gate.name)));
  const paths = criticalPathSeconds(gates, durations);
  const order = new Map(gates.map((gate, index) => [gate.name, index]));

  const ready = gates.filter(
    (gate) =>
      states.get(gate.name) === "pending" &&
      gate.needs.every((need) => states.get(need) === "passed") &&
      !(gate.pool === "timing" && othersOpen),
  );
  // Timing gates keep list order; every other gate goes longest path first, then list order.
  ready.sort((a, b) => {
    if (a.pool === "timing" && b.pool === "timing") return order.get(a.name) - order.get(b.name);
    return paths.get(b.name) - paths.get(a.name) || order.get(a.name) - order.get(b.name);
  });

  const starts = [];
  for (const gate of ready) {
    const size = poolSizes[gate.pool] ?? Infinity;
    if ((poolCounts.get(gate.pool) ?? 0) >= size) continue;
    if (gate.uses.some((resource) => busyResources.has(resource))) continue;
    starts.push(gate);
    poolCounts.set(gate.pool, (poolCounts.get(gate.pool) ?? 0) + 1);
    gate.uses.forEach((resource) => busyResources.add(resource));
  }
  return starts;
}

/** The command line of a gate in this run: in `--fast`, `fastArgs` are replaced by `passedArgs`. */
export function commandFor(gate, { fast = false, passedArgs = null } = {}) {
  if (!fast || !gate.fastArgs || passedArgs === null) return [...gate.run];
  return [...gate.run.slice(0, gate.run.length - gate.fastArgs.length), ...passedArgs];
}
