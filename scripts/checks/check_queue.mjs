// Storage of the check queue (decided 2026-12-09, the user's request: sessions must not each run a full
// check at once; one runner tests every session's commits together, once, and pushes on a pass).
// Overview of the whole queue: engine `CLAUDE.md`, "Check queue".
//
// One folder for the whole PC (`queueFolder()`; `RETREAT_CHECK_QUEUE_DIR` overrides it, for tests):
//   pending/<id>.json   a submitted commit waiting for a batch (written by `queue_submit.mjs`)
//   results/<id>.json   what happened to it: status running | pass | fail (written by the runner)
//   logs/               the full-check output of every batch run
//   work/<repo>/        the runner's own clone of each repository (keeps its `target/` warm)
//   runner.json         the live runner's process id (one runner at a time)
//
// Pure apart from the file system and the clock, so `check_queue.test.mjs` checks it in a temp folder.

import { mkdirSync, readFileSync, readdirSync, renameSync, unlinkSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { join } from "node:path";

import { RISK_LEVELS } from "./lane_plan.mjs";

/** The one queue folder of the PC. */
export function queueFolder() {
  if (process.env.RETREAT_CHECK_QUEUE_DIR) return process.env.RETREAT_CHECK_QUEUE_DIR;
  const base = process.env.LOCALAPPDATA ?? join(homedir(), ".local", "share");
  return join(base, "retreat-check-queue");
}

/**
 * Where the runner's clones live (decided 2026-12-11, migration task B): NOT inside the queue folder. The queue
 * folder is in `%LOCALAPPDATA%`, which a session started from the Claude app sees through the app's package
 * virtualization (`...\\Packages\\Claude_...\\LocalCache\\Local\\...`): a clone there has a 160-character prefix and
 * the C++ build fails with "path too long" (Windows long paths are off, MAX_PATH 260). A short folder next to
 * `C:/retreat-tools` keeps the prefix near 30 characters. `RETREAT_CHECK_WORK_DIR` overrides; with
 * `RETREAT_CHECK_QUEUE_DIR` set or another folder given (tests) the clones stay inside it. A new clone path is added to
 * `SCCACHE_BASEDIRS` (root CLAUDE.md).
 */
export function workFolder(folder = queueFolder()) {
  if (process.env.RETREAT_CHECK_WORK_DIR) return process.env.RETREAT_CHECK_WORK_DIR;
  if (process.platform === "win32" && folder === queueFolder() && !process.env.RETREAT_CHECK_QUEUE_DIR) return "C:/retreat-queue-work";
  return join(folder, "work");
}

/** Makes the queue's folders and returns the folder. */
export function ensureQueueFolders(folder = queueFolder()) {
  for (const name of ["pending", "results", "logs"]) mkdirSync(join(folder, name), { recursive: true });
  mkdirSync(workFolder(folder), { recursive: true });
  return folder;
}

/** Writes a JSON file whole or not at all (temp file, then rename). */
function writeJsonAtomically(path, value) {
  const temp = `${path}.tmp-${process.pid}`;
  writeFileSync(temp, `${JSON.stringify(value, null, 2)}\n`);
  renameSync(temp, path);
}

function readJsonOrNull(path) {
  try {
    return JSON.parse(readFileSync(path, "utf8"));
  } catch {
    return null;
  }
}

/** A new submission id: sorts by submission time, unique per submitter. */
export function newSubmissionId(now = Date.now()) {
  const suffix = Math.floor(Math.random() * 0x10000).toString(16).padStart(4, "0");
  return `${String(now).padStart(14, "0")}-${suffix}`;
}

/**
 * The risk a batch is checked at: the highest of its submissions (the user's rule, 2026-12-10: only
 * high-risk work runs the full check). A submission without a risk (one queued before risks existed)
 * counts as high.
 */
export function batchRisk(entries) {
  const rank = (entry) => RISK_LEVELS.indexOf(RISK_LEVELS.includes(entry.risk) ? entry.risk : "high");
  return RISK_LEVELS[Math.max(0, ...entries.map(rank))];
}

/**
 * The check command for a risk. High adds nothing, so a repository whose pinned engine runner predates
 * `--risk` still runs its full check; low and medium need a runner with `--risk` (engine 2026-12-10).
 */
export function checkCommandForRisk(baseCommand, risk) {
  return risk === "high" ? baseCommand : `${baseCommand} --risk ${risk}`;
}

/** Adds a submission `{ id, repoPath, originUrl, commit, label, risk }` to the pending list. */
export function enqueue(entry, folder = queueFolder(), now = new Date()) {
  ensureQueueFolders(folder);
  const stored = { ...entry, submittedAt: now.toISOString() };
  writeJsonAtomically(join(folder, "pending", `${entry.id}.json`), stored);
  writeResult({ id: entry.id, status: "waiting", note: "waiting for the next batch" }, folder);
  return stored;
}

/** The pending submissions, oldest first. */
export function listPending(folder = queueFolder()) {
  let names = [];
  try {
    names = readdirSync(join(folder, "pending")).filter((name) => name.endsWith(".json"));
  } catch {
    return [];
  }
  return names
    .sort()
    .map((name) => readJsonOrNull(join(folder, "pending", name)))
    .filter(Boolean);
}

/** Takes a submission off the pending list (after its final result is written). */
export function removePending(id, folder = queueFolder()) {
  try {
    unlinkSync(join(folder, "pending", `${id}.json`));
  } catch {}
}

/** Writes the result of a submission: `{ id, status: waiting|running|pass|fail, note, log? }`. */
export function writeResult(result, folder = queueFolder(), now = new Date()) {
  ensureQueueFolders(folder);
  writeJsonAtomically(join(folder, "results", `${result.id}.json`), { ...result, updatedAt: now.toISOString() });
}

/** The result of a submission, or `null` when there is none. */
export function readResult(id, folder = queueFolder()) {
  return readJsonOrNull(join(folder, "results", `${id}.json`));
}

/** Whether a result is final (the submitter can stop waiting). */
export function isFinal(result) {
  return result?.status === "pass" || result?.status === "fail";
}

function runnerFile(folder) {
  return join(folder, "runner.json");
}

/** Whether process `pid` still runs (signal 0 tests without signalling). */
export function processIsAlive(pid) {
  if (!Number.isInteger(pid) || pid <= 0) return false;
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return error.code === "EPERM";
  }
}

/** The runner process id in `runner.json` when that process lives, else `null`. */
export function liveRunnerPid(folder = queueFolder(), isAlive = processIsAlive) {
  const holder = readJsonOrNull(runnerFile(folder));
  return holder && isAlive(holder.pid) ? holder.pid : null;
}

/** Becomes the one runner. Returns `true` when taken, `false` when another live runner exists. */
export function takeRunner(folder = queueFolder(), pid = process.pid, isAlive = processIsAlive) {
  ensureQueueFolders(folder);
  const body = `${JSON.stringify({ pid, since: new Date().toISOString() }, null, 2)}
`;
  for (let attempt = 0; attempt < 3; attempt += 1) {
    try {
      // "wx" fails when the file exists, so two starters never both become the runner.
      writeFileSync(runnerFile(folder), body, { flag: "wx" });
      return true;
    } catch (error) {
      if (error.code !== "EEXIST") throw error;
    }
    const holder = readJsonOrNull(runnerFile(folder));
    if (holder && holder.pid !== pid && isAlive(holder.pid)) return false;
    try {
      unlinkSync(runnerFile(folder)); // a dead (or unreadable) holder: take over
    } catch {}
  }
  return false;
}

/** Names `pid` the runner: a runner handing over to the one it started. */
export function giveRunner(folder, pid) {
  writeJsonAtomically(join(folder, "runner.json"), { pid, since: new Date().toISOString() });
}

/** Gives the runner role up (safe when it was taken over). */
export function releaseRunner(folder = queueFolder(), pid = process.pid) {
  const holder = readJsonOrNull(runnerFile(folder));
  if (holder?.pid === pid) {
    try {
      unlinkSync(runnerFile(folder));
    } catch {}
  }
}
