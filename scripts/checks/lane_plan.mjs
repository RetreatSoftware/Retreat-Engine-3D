// Lane planning: which gates a run selects and which of them may start now. Pure (no processes, no
// clock), so `lane_plan.test.mjs` checks every rule; `run_checks.mjs` calls it whenever a gate ends.
//
// Rules (one place):
// - A gate starts only when every gate it `needs` passed. A need that failed or was skipped skips it.
// - Two gates that `use` one resource never run at once (Cargo's lock on one target folder).
// - A pool runs at most its size at once (`poolSizes`; a missing size means no limit).
// - `timing` gates (network, full loop, load) start only when every other selected gate has ended,
//   at most the timing pool's size at once (`--jobs-timing`, default 1: two at once failed the browser
//   full loop, measured 2026-12-10), longest first. After any
//   failure they are skipped (unless `keepGoing`): a red run cannot be committed, and they are the
//   slowest gates. (Tried 2026-12-10 and dropped: starting them beside the other lanes as soon as their
//   needs passed. On a quiet PC browser checks timed out and the network check missed an event, 13 min
//   and red; they measure real-time play and cannot share the PC with browser pages.)
// - A gate that `uses` RUN_ALONE starts only when no other gate runs, and no gate starts while it runs
//   (the load run: its server's tick time must be its own work).
// - Among the gates that may start, the one with the longest path of known durations through the gates
//   that need it goes first (the classic critical-path rule): a build that unblocks forty verify
//   scripts starts before a short test, and the longest verify scripts start first so the last wave is
//   short. The timing gates queue behind each other in their small pool, so each counts at least its
//   share of all timing work (`criticalPathSeconds`): the build they need then starts before a test of
//   similar length on the same Cargo lock (decided 2026-12-10: in Dungeon-Crawler's full check the 4 min
//   test held the lock while forty native scripts waited for the build). Durations come from the
//   previous run (`target/checks/durations.json`); unknown ones count as `UNKNOWN_DURATION_SECONDS`.

/** A resource meaning "the whole PC": a gate that uses it runs with no other gate. */
export const RUN_ALONE = "run-alone";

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
 * The automated tests of every repository, by gate name (the one list; the user's rule, 2026-12-17: the full check
 * is removed, a check runs only automated tests). A run without `--only` starts these and nothing else: no format,
 * lint, ASan, release build, verify script, browser or timing gate. Those gates stay in the gate lists as tools a
 * session starts by name (`--only`, `--fast --verify`). A new test suite is added here.
 */
export const TEST_GATES = ["test", "node_tests", "cpp_native", "cpp_web", "cpp_changed", "items_python", "ui_art_python", "platform:unit"];

/**
 * The gates a run executes, in list order.
 * - default: the automated tests (`testGates`) of mode "full" or "both".
 * - fast: the automated tests of mode "fast" or "both", plus the gates named in `verify` (with their needs).
 * - only: just the named gates (names or `prefix:`), plus everything they need.
 * - skip: removes the named gates (a gate that needs a removed gate is then skipped when run).
 * Throws when a selector matches no gate, so a typo does not silently run nothing.
 */
export function selectGates(gates, { fast = false, verify = [], only = null, skip = [], testGates = TEST_GATES } = {}) {
  const byName = new Map(gates.map((gate) => [gate.name, gate]));
  const requireMatch = (selectors, option) => {
    for (const selector of selectors) {
      if (!gates.some((gate) => matchesSelector(gate.name, [selector]))) {
        throw new Error(`${option} ${selector}: no gate is called that; nothing was run. The gates are: ${gates.map((gate) => gate.name).join(", ")}`);
      }
    }
  };
  requireMatch(verify, "--verify");
  requireMatch(only ?? [], "--only");
  requireMatch(skip, "--skip");
  const isTest = (gate) => matchesSelector(gate.name, testGates);
  let chosen;
  if (only) {
    chosen = gates.filter((gate) => matchesSelector(gate.name, only));
  } else if (fast) {
    chosen = gates.filter((gate) => (gate.mode !== "full" && isTest(gate)) || matchesSelector(gate.name, verify));
  } else {
    chosen = gates.filter((gate) => gate.mode !== "fast" && isTest(gate));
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
export function criticalPathSeconds(gates, durations, timingLanes = 1) {
  const dependents = new Map(gates.map((gate) => [gate.name, []]));
  for (const gate of gates) for (const need of gate.needs) dependents.get(need)?.push(gate.name);
  const duration = (name) => durations[name] ?? UNKNOWN_DURATION_SECONDS;
  const timingNames = new Set(gates.filter((gate) => gate.pool === "timing").map((gate) => gate.name));
  // The timing gates queue behind each other in their pool: together they need this long per lane.
  const timingShare = [...timingNames].reduce((sum, name) => sum + duration(name), 0) / Math.max(1, timingLanes);
  const memo = new Map();
  const length = (name) => {
    if (memo.has(name)) return memo.get(name);
    const own = timingNames.has(name) ? Math.max(duration(name), timingShare) : duration(name);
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
export function gatesToStart(gates, states, poolSizes, durations = {}, { keepGoing = false } = {}) {
  const running = gates.filter((gate) => states.get(gate.name) === "running");
  const busyResources = new Set(running.flatMap((gate) => gate.uses));
  const poolCounts = new Map();
  for (const gate of running) poolCounts.set(gate.pool, (poolCounts.get(gate.pool) ?? 0) + 1);
  const anyFailed = [...states.values()].some((state) => state === "failed");
  const paths = criticalPathSeconds(gates, durations, poolSizes.timing ?? 1);
  const order = new Map(gates.map((gate, index) => [gate.name, index]));

  const othersOpen = gates.some((gate) => gate.pool !== "timing" && ["pending", "running"].includes(states.get(gate.name)));
  const ready = gates.filter(
    (gate) =>
      states.get(gate.name) === "pending" &&
      gate.needs.every((need) => states.get(need) === "passed") &&
      !(gate.pool === "timing" && (othersOpen || (anyFailed && !keepGoing))),
  );
  // Timing gates longest first by their own duration; every other gate longest path first; then list order.
  const timingSeconds = (gate) => durations[gate.name] ?? UNKNOWN_DURATION_SECONDS;
  ready.sort((a, b) => {
    if (a.pool === "timing" && b.pool === "timing") return timingSeconds(b) - timingSeconds(a) || order.get(a.name) - order.get(b.name);
    return paths.get(b.name) - paths.get(a.name) || order.get(a.name) - order.get(b.name);
  });

  // A gate that runs alone holds everything while it runs, and waits until nothing else runs.
  if (running.some((gate) => gate.uses.includes(RUN_ALONE))) return [];
  const starts = [];
  for (const gate of ready) {
    if (gate.uses.includes(RUN_ALONE)) {
      if (running.length === 0 && starts.length === 0) return [gate];
      continue;
    }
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
