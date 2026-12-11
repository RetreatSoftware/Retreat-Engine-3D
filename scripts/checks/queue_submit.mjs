// Submits the current commit of the repository you are in to the check queue (decided 2026-12-09).
// Overview: engine `CLAUDE.md`, "Check queue".
//
//   node scripts/checks/queue_submit.mjs --risk low|medium|high [--wait] [--timeout-minutes <n>] [--no-runner]
//
// `--risk` is required: the task's risk, chosen by the rubric in the root `CLAUDE.md` ("When to run which
// checks"). The batch is checked at the highest risk in it; only high runs the full check
// (`RISK_POOLS` in lane_plan.mjs).
//
// Commit first: only the committed HEAD is submitted (uncommitted changes are refused, so what is tested
// is what you meant). Starts the queue runner when none runs. With `--wait` it prints the status until the
// result is final and exits 0 on pass, 1 on fail (the runner's log path is printed). Without `--wait` it
// prints the submission id and returns at once; read the result later with
// `node scripts/checks/queue_status.mjs <id>`. After a pass your commit is in `origin/main`: run
// `git pull --ff-only` (never push `main` yourself; the runner does).

import { spawn } from "node:child_process";
import { closeSync, cpSync, mkdirSync, openSync, readdirSync, rmSync, statSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

import { localDepsAreOn } from "../dev/local_deps.mjs";
import { RISK_LEVELS } from "./lane_plan.mjs";
import { enqueue, ensureQueueFolders, isFinal, liveRunnerPid, newSubmissionId, queueFolder, readResult } from "./check_queue.mjs";
import { git, submissionRef } from "./queue_git.mjs";

const POLL_MS = 5000;
const DEFAULT_TIMEOUT_MINUTES = 480;
const CHECKS_FOLDER = dirname(fileURLToPath(import.meta.url));

/** Copies older than this belong to no live runner (a runner exits after 15 idle minutes). */
const STALE_RUNNER_CODE_MS = 7 * 24 * 60 * 60 * 1000;

/**
 * Copies the check scripts into the queue folder and returns the copy's `queue_runner.mjs`. The runner
 * outlives its starter, which may be a worktree that is removed minutes later: it must neither run from
 * there nor hold it as its working directory (Windows then cannot delete it).
 */
export function copyRunnerCode(folder) {
  // A folder of its own per start: several waiting submitters may start a runner at the same moment, and
  // none may delete the code another one's runner is loading.
  const copies = join(folder, "runner-code");
  mkdirSync(copies, { recursive: true });
  for (const name of readdirSync(copies)) {
    try {
      const old = join(copies, name);
      if (Date.now() - statSync(old).mtimeMs > STALE_RUNNER_CODE_MS) rmSync(old, { recursive: true, force: true });
    } catch {
      // Another starter removed it.
    }
  }
  const copy = join(copies, `${Date.now()}-${process.pid}`);
  cpSync(CHECKS_FOLDER, copy, { recursive: true });
  return join(copy, "queue_runner.mjs");
}

/** Starts the queue runner in the background when no live runner exists. */
export function ensureRunner(folder = queueFolder()) {
  if (liveRunnerPid(folder) !== null) return;
  ensureQueueFolders(folder);
  const runner = copyRunnerCode(folder);
  const fd = openSync(join(folder, "logs", "runner.log"), "a");
  const child = spawn(process.execPath, [runner], { cwd: folder, detached: true, stdio: ["ignore", fd, fd], windowsHide: true });
  child.unref();
  closeSync(fd);
  console.log(`queue: started the runner (process ${child.pid}; its log is ${join(folder, "logs", "runner.log")})`);
}

/** Submits HEAD of the repository in `cwd`. Returns the stored entry. Throws with what to do on a mistake. */
export function submitHead(cwd, risk, folder = queueFolder()) {
  if (!RISK_LEVELS.includes(risk)) {
    throw new Error(`queue_submit: --risk ${RISK_LEVELS.join("|")} is required (got ${JSON.stringify(risk ?? null)}); choose it with the rubric in the root CLAUDE.md, "When to run which checks"`);
  }
  const repoPath = git(["rev-parse", "--show-toplevel"], cwd).output;
  if (localDepsAreOn(repoPath)) {
    throw new Error(`queue_submit: ${repoPath} builds against local checkouts (scripts/dev/local_deps.mjs is on); run \`node ../Retreat-Engine-3D/scripts/dev/local_deps.mjs off\` there, rebuild, and submit again (the queue tests the pinned commits)`);
  }
  if (process.env.RETREAT_CORESDK_DIR) {
    throw new Error(`queue_submit: RETREAT_CORESDK_DIR is set (${process.env.RETREAT_CORESDK_DIR}): builds use that CoreSDK checkout, the queue tests the commit in <C++ folder>/coresdk.pin; unset it (\`Remove-Item Env:RETREAT_CORESDK_DIR\`), rebuild, and submit again`);
  }
  const dirty = git(["status", "--porcelain", "--untracked-files=no"], repoPath).output;
  if (dirty) throw new Error(`queue_submit: ${repoPath} has uncommitted changes to tracked files; commit them first (only the committed HEAD is tested):\n${dirty}`);
  const originUrl = git(["remote", "get-url", "origin"], repoPath).output;
  const commit = git(["rev-parse", "HEAD"], repoPath).output;
  const branch = git(["rev-parse", "--abbrev-ref", "HEAD"], repoPath).output;
  const id = newSubmissionId();
  git(["update-ref", submissionRef(id), commit], repoPath); // keeps the commit fetchable by the runner
  return enqueue({ id, repoPath, originUrl, commit, risk, label: `${branch}@${commit.slice(0, 8)} (${repoPath}, ${risk} risk)` }, folder);
}

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

/** Prints the status until the result is final or the time is up. Returns the exit code. */
export async function waitForResult(id, { folder = queueFolder(), timeoutMinutes = DEFAULT_TIMEOUT_MINUTES, restartRunner = true } = {}) {
  const deadline = Date.now() + timeoutMinutes * 60_000;
  let shown = "";
  while (Date.now() < deadline) {
    const result = readResult(id, folder);
    const line = result ? `${result.status}: ${result.note}` : "no result yet";
    if (line !== shown) console.log(`queue: ${id} ${line}`);
    shown = line;
    if (isFinal(result)) {
      if (result.log) console.log(`queue: full check log: ${result.log}`);
      if (result.status === "pass") console.log("queue: your commit is in origin/main. Run `git pull --ff-only` to bring it here.");
      return result.status === "pass" ? 0 : 1;
    }
    if (restartRunner) ensureRunner(folder); // a runner that died leaves the submission pending: start another
    await sleep(POLL_MS);
  }
  console.log(`queue: ${id} still not final after ${timeoutMinutes} min; read it later with: node scripts/checks/queue_status.mjs ${id}`);
  return 2;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2);
  const timeout = args.includes("--timeout-minutes") ? Number(args[args.indexOf("--timeout-minutes") + 1]) : DEFAULT_TIMEOUT_MINUTES;
  try {
    const entry = submitHead(process.cwd(), args.includes("--risk") ? args[args.indexOf("--risk") + 1] : undefined);
    console.log(`queue: submitted ${entry.id}: ${entry.label}`);
    if (!args.includes("--no-runner")) ensureRunner();
    process.exit(args.includes("--wait") ? await waitForResult(entry.id, { timeoutMinutes: timeout, restartRunner: !args.includes("--no-runner") }) : 0);
  } catch (error) {
    console.error(error.message);
    process.exit(1);
  }
}
