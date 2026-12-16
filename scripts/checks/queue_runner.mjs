// The check queue runner (decided 2026-12-09, the user's request: one full check for every session).
// Overview: engine `CLAUDE.md`, "Check queue".
//
//   node scripts/checks/queue_runner.mjs [--once] [--idle-minutes <n>] [--check-command "<command>"]
//
// `queue_submit.mjs` starts it when none runs, so nobody starts it by hand. One runner at a time on the
// PC. A cycle takes every pending submission of one repository and:
//   1. merges them onto `origin/main` in its own clone, in submission order (a submission that does not
//      merge cleanly fails alone: "rebase on origin/main and submit again");
//   2. runs the check once on the result (`node scripts/verify/all.mjs`, with `--risk` at the batch's
//      highest risk: only high is the full check; `batchRisk`, `checkCommandForRisk`);
//   3. pass: pushes to `origin/main`; every submission in the batch gets "pass";
//      fail: bisects the batch (`bisect_prefix.mjs`) to the one submission that broke it, fails only
//      that one (with its log), pushes the verified submissions before it, and leaves the ones after it
//      pending for the next cycle;
//   4. a push refused because `main` moved leaves the batch pending (up to `MAX_PUSH_ATTEMPTS` times).
// The runner exits when the queue has been empty for `--idle-minutes` (default 15), or after one cycle
// with `--once`. Before a batch it replaces itself when `origin/main` has other check scripts (`queue_reload.mjs`).

import { spawn, spawnSync } from "node:child_process";
import { closeSync, openSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

import { firstFailingPrefix } from "./bisect_prefix.mjs";
import { batchRisk, checkCommandForRisk, ensureQueueFolders, giveRunner, listPending, queueFolder, releaseRunner, removePending, takeRunner, workFolder, writeResult } from "./check_queue.mjs";
import {
  dropSubmissionRef,
  ensureWorkClone,
  fetchSubmission,
  assertSubmissionsContained,
  headCommit,
  mergeSubmissions,
  pushToMain,
  resetToMain,
  workFolderName,
} from "./queue_git.mjs";
import { newerCheckScripts, writeCheckScripts } from "./queue_reload.mjs";

const DEFAULT_CHECK_COMMAND = "node scripts/verify/all.mjs";
const DEFAULT_IDLE_MINUTES = 15;
const POLL_MS = 5000;
const MAX_PUSH_ATTEMPTS = 3;
// A C++ batch may wait for another session's vcpkg install (48 min seen) and then build Dawn itself.
const CHECK_TIMEOUT_MS = 6 * 60 * 60 * 1000;
/** Where this runner's check scripts are, for a repository whose `all.mjs` loads them (the template). */
const CHECKS_FOLDER = dirname(fileURLToPath(import.meta.url));

/** Marks a submission as finished (`pass` or `fail`), removes it from the queue and frees its ref. */
function finish(entry, status, note, folder, extra = {}) {
  writeResult({ id: entry.id, status, note, label: entry.label, ...extra }, folder);
  removePending(entry.id, folder);
  dropSubmissionRef(entry);
}

/** Ends a check and everything it started (ending only the shell leaves cmake, ninja and Chrome running). */
function killCheck(child) {
  if (process.platform === "win32") spawnSync("taskkill", ["/PID", String(child.pid), "/T", "/F"], { stdio: "ignore", windowsHide: true });
  else child.kill("SIGKILL");
}

/**
 * Runs the check in the work clone; its whole output goes to `logPath`. A check that outlives
 * `timeoutMs` throws (a queue error, retried): it says nothing about any one commit.
 */
export function runCheck(workPath, checkCommand, logPath, timeoutMs = CHECK_TIMEOUT_MS) {
  const fd = openSync(logPath, "w");
  const env = { ...process.env, RETREAT_CHECKS_DIR: CHECKS_FOLDER };
  return new Promise((resolve, reject) => {
    const child = spawn(checkCommand, { cwd: workPath, env, shell: true, stdio: ["ignore", fd, fd], windowsHide: true });
    let timedOut = false;
    const timer = setTimeout(() => {
      timedOut = true;
      killCheck(child);
    }, timeoutMs);
    const end = (settle) => {
      clearTimeout(timer);
      closeSync(fd);
      settle();
    };
    child.on("error", (error) => end(() => reject(new Error(`could not start the check ${checkCommand}: ${error.message}`))));
    child.on("exit", (code) =>
      end(() => {
        if (timedOut) reject(Object.assign(new Error(`the check ran longer than ${timeoutMs / 60_000} min and was ended (log ${logPath})`), { timedOut: true }));
        else resolve({ passed: code === 0, log: logPath });
      }),
    );
  });
}

/**
 * Processes one cycle: one repository's pending submissions. Returns `true` when it did work and
 * `false` when the queue was empty. `attempts` counts refused pushes per submission id.
 */
export async function processQueue({ folder = queueFolder(), checkCommand = DEFAULT_CHECK_COMMAND, mainBranch = "main", log = console.log, attempts = new Map() } = {}) {
  ensureQueueFolders(folder);
  const pending = listPending(folder);
  if (pending.length === 0) return false;
  const batch = pending.filter((entry) => entry.originUrl === pending[0].originUrl);
  const workPath = join(workFolder(folder), workFolderName(pending[0].originUrl));
  const logName = (suffix) => join(folder, "logs", `${batch[0].id}-${suffix}.log`);
  // Crash minidumps of the checked apps (engine `crash_dump.hpp`) outlive the clone, which is reset and may be cleaned.
  process.env.RETREAT_CRASH_DIR = join(folder, "crashes");
  const setAll = (entries, status, note) => entries.forEach((entry) => writeResult({ id: entry.id, status, note, label: entry.label }, folder));

  const risk = batchRisk(batch);
  const riskCommand = checkCommandForRisk(checkCommand, risk);
  log(`queue: batch of ${batch.length} for ${pending[0].originUrl} at ${risk} risk: ${batch.map((entry) => entry.label).join(", ")}`);
  setAll(batch, "running", "in the current batch");
  ensureWorkClone(pending[0].originUrl, workPath);

  const fetched = [];
  for (const entry of batch) {
    const { ok, error } = fetchSubmission(workPath, entry);
    // A failed fetch is retried like any queue error (it failed once with no message at all, 2026-12-09,
    // while the commit was there); only after 3 errors in a row does the submission fail.
    if (!ok) throw new Error(`could not fetch commit ${entry.commit} of ${entry.label} from ${entry.repoPath}: ${error}`);
    fetched.push(entry);
  }
  resetToMain(workPath, mainBranch);
  const { merged, conflicts } = mergeSubmissions(workPath, fetched);
  for (const entry of conflicts) {
    finish(entry, "fail", `does not merge with origin/${mainBranch} and the submissions before it: rebase on origin/${mainBranch}, fix the conflicts, and submit again`, folder);
  }
  if (merged.length === 0) return true;

  const failLogs = new Map(); // prefix length -> log of the failing run
  const checkPrefix = async (count) => {
    resetToMain(workPath, mainBranch);
    const prefix = merged.slice(0, count);
    const again = mergeSubmissions(workPath, prefix);
    // The same merges succeeded a moment ago; if they do not now, or leave a commit out, the clone is damaged.
    if (again.conflicts.length > 0) throw new Error(`merging the prefix of ${count} submission(s) again hit a conflict in ${workPath}, though it merged before`);
    assertSubmissionsContained(workPath, prefix);
    const run = await runCheck(workPath, riskCommand, logName(`p${count}`));
    if (!run.passed) failLogs.set(count, run.log);
    log(`queue: prefix of ${count}/${merged.length}: ${run.passed ? "pass" : "FAIL"} (${run.log})`);
    return run;
  };

  const whole = await checkPrefix(merged.length);
  let passing = merged;
  if (!whole.passed) {
    const culpritNumber = await firstFailingPrefix(merged.length, async (count) => !(await checkPrefix(count)).passed);
    const culprit = merged[culpritNumber - 1];
    finish(culprit, "fail", `the ${risk}-risk check fails with this submission (log below); fix it and submit again`, folder, { log: failLogs.get(culpritNumber) });
    passing = merged.slice(0, culpritNumber - 1);
    const later = merged.slice(culpritNumber);
    setAll(later, "waiting", "waiting for the next batch (the batch before it was split)");
    if (passing.length > 0) {
      resetToMain(workPath, mainBranch);
      mergeSubmissions(workPath, passing); // already verified as a prefix by the bisection
      assertSubmissionsContained(workPath, passing);
    }
  }
  if (passing.length === 0) return true;

  const pushed = pushToMain(workPath, mainBranch);
  if (!pushed.ok) {
    for (const entry of passing) attempts.set(entry.id, (attempts.get(entry.id) ?? 0) + 1);
    const exhausted = passing.filter((entry) => attempts.get(entry.id) >= MAX_PUSH_ATTEMPTS);
    for (const entry of exhausted) finish(entry, "fail", `push to origin/${mainBranch} refused ${MAX_PUSH_ATTEMPTS} times: ${pushed.error}`, folder);
    setAll(passing.filter((entry) => !exhausted.includes(entry)), "waiting", `origin/${mainBranch} moved; waiting for the next batch`);
    return true;
  }
  const commit = headCommit(workPath);
  for (const entry of passing) finish(entry, "pass", `${risk}-risk check passed, tested together with ${passing.length - 1} other submission(s) and pushed to origin/${mainBranch}`, folder, { mergedCommit: commit, log: whole.log });
  return true;
}

const INFRA_FAILURES_BEFORE_FAIL = 3;

/**
 * `processQueue`, but an error in the queue itself (git, the disk) never kills the runner or blames a
 * commit: the batch waits and is tried again, and only after `INFRA_FAILURES_BEFORE_FAIL` errors in a row
 * does it fail, with a note that says the queue is at fault. `infra` counts errors per first submission id.
 */
export async function processQueueSafely({ infra = new Map(), ...options } = {}) {
  const folder = options.folder ?? queueFolder();
  const log = options.log ?? console.log;
  try {
    const worked = await processQueue({ ...options, folder, log });
    return worked;
  } catch (error) {
    const pending = listPending(folder);
    const batch = pending.filter((entry) => entry.originUrl === pending[0]?.originUrl);
    log(`queue: runner error (the queue's own, not a commit's): ${error.message}`);
    // A check that ran out of its hours is not tried again: three tries would stall every repository for most of a day.
    const count = error.timedOut ? INFRA_FAILURES_BEFORE_FAIL : (infra.get(batch[0]?.id) ?? 0) + 1;
    if (batch[0]) infra.set(batch[0].id, count);
    for (const entry of batch) {
      if (count >= INFRA_FAILURES_BEFORE_FAIL) finish(entry, "fail", `queue infrastructure error, not a problem of your commit (${count} times in a row): ${error.message}`, folder);
      else writeResult({ id: entry.id, status: "waiting", note: `queue error ${count} of ${INFRA_FAILURES_BEFORE_FAIL}, trying again: ${error.message}`, label: entry.label }, folder);
    }
    return true;
  }
}

/** Starts the runner of another code folder, detached, with this runner's log. Returns its process id. */
function startRunner(codeFolder, folder, args) {
  const fd = openSync(join(folder, "logs", "runner.log"), "a");
  const child = spawn(process.execPath, [join(codeFolder, "queue_runner.mjs"), ...args], { cwd: folder, detached: true, stdio: ["ignore", fd, fd], windowsHide: true });
  child.unref();
  closeSync(fd);
  return child.pid;
}

/**
 * When a batch waits and `origin/main` has other check scripts than `codeFolder`, starts a runner from them and
 * names it the runner (so no submitter starts another in between). Returns `true` when this runner must stop.
 */
export function handOver({ folder, codeFolder = CHECKS_FOLDER, start = startRunner, args = [], log = console.log }) {
  if (listPending(folder).length === 0) return false;
  const files = newerCheckScripts(workFolder(folder), codeFolder);
  if (!files) return false;
  const next = writeCheckScripts(files, join(folder, "runner-code", `${Date.now()}-${process.pid}`));
  const pid = start(next, folder, args);
  giveRunner(folder, pid);
  log(`queue: scripts/checks changed on origin/main; process ${pid} takes over with the new code (${next})`);
  return true;
}

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

/** Runs cycles until the queue stays empty for `idleMinutes` (or once). */
export async function runQueue({ folder = queueFolder(), once = false, idleMinutes = DEFAULT_IDLE_MINUTES, checkCommand = DEFAULT_CHECK_COMMAND, log = console.log, args = [] } = {}) {
  if (!takeRunner(folder)) {
    log("queue: another runner is already running");
    return 0;
  }
  process.once("exit", () => releaseRunner(folder));
  const attempts = new Map();
  const infra = new Map();
  let idleSince = Date.now();
  try {
    for (;;) {
      // `--once` runs the code it was started with.
      if (!once && handOver({ folder, args, log })) break;
      const worked = await processQueueSafely({ folder, checkCommand, log, attempts, infra });
      if (worked) {
        idleSince = Date.now();
        if (once) break;
        continue;
      }
      if (once || Date.now() - idleSince > idleMinutes * 60_000) break;
      await sleep(POLL_MS);
    }
  } finally {
    releaseRunner(folder);
  }
  return 0;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2);
  const value = (name) => (args.includes(name) ? args[args.indexOf(name) + 1] : undefined);
  const code = await runQueue({
    args,
    once: args.includes("--once"),
    idleMinutes: value("--idle-minutes") ? Number(value("--idle-minutes")) : DEFAULT_IDLE_MINUTES,
    checkCommand: value("--check-command") ?? DEFAULT_CHECK_COMMAND,
  });
  process.exit(code);
}
