// The git steps of the check queue runner, each one small and named for what it does.
// The runner keeps its own clone of each repository (`work/<repo>/`): never a session's folder, so a
// session's uncommitted files can neither break nor be broken by a batch, and the clone's `target/`
// stays warm between batches.

import { spawnSync } from "node:child_process";
import { existsSync, readdirSync, rmSync, unlinkSync } from "node:fs";
import { join } from "node:path";

const GIT_START_ATTEMPTS = 4;
const GIT_START_RETRY_MS = 2000;
const RESET_ATTEMPTS = 5;
const RESET_RETRY_MS = 3000;

/** The ref a submitter creates in its own repository to keep its commit fetchable (`queue_submit.mjs`). */
export function submissionRef(id) {
  return `refs/retreat-queue/${id}`;
}

/** Runs git in `cwd`. Throws with the command and git's message unless `allowFail`. */
export function git(args, cwd, { allowFail = false } = {}) {
  let result = spawnSync("git", args, { cwd, encoding: "utf8", windowsHide: true });
  // A git that did not run at all (no exit status: the process could not start or was killed) is retried:
  // on a busy PC this happened with no message at all (found 2026-12-09, six empty failures in a row).
  for (let attempt = 1; result.status === null && attempt < GIT_START_ATTEMPTS; attempt += 1) {
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, GIT_START_RETRY_MS);
    result = spawnSync("git", args, { cwd, encoding: "utf8", windowsHide: true });
  }
  const ok = result.status === 0;
  const output = (result.stdout ?? "").trim();
  const error = describeFailure(result);
  if (!ok && !allowFail) throw new Error(`git ${args.join(" ")} (in ${cwd}) failed: ${error || output}`);
  return { ok, output, error };
}

/** What went wrong in a failed git run: its message, else why it did not run (never an empty string). */
export function describeFailure(result) {
  const message = (result.stderr ?? "").trim();
  if (message) return message;
  if (result.error) return `could not run git: ${result.error.message}`;
  if (result.status === null) return `git was ended by signal ${result.signal ?? "unknown"} before it exited`;
  return result.status === 0 ? "" : `git exited with status ${result.status} and no message`;
}

/** A short folder name for a repository's origin URL: its last path segment (`Retreat-Engine-3D`, no `.git`) in letters, digits and `_`. */
export function workFolderName(originUrl) {
  const last = originUrl.replace(/[\\/]+$/, "").replace(/\.git$/, "").split(/[\\/:]/).pop();
  return last.replace(/[^A-Za-z0-9]+/g, "_").slice(-40);
}

/** Clones `originUrl` into `workPath` once and sets the identity of the merge commits. */
export function ensureWorkClone(originUrl, workPath) {
  if (existsSync(join(workPath, ".git"))) return;
  git(["clone", "--quiet", originUrl, workPath], process.cwd());
  git(["config", "user.name", "Retreat check queue"], workPath);
  git(["config", "user.email", "check-queue@retreat.local"], workPath);
}

/**
 * Deletes the `.git/*.lock` files a killed git left (found 2026-12-09: `ORIG_HEAD.lock` blocked every merge).
 * Safe because one runner at a time works in a clone and it runs no git while it calls this.
 */
export function removeStaleGitLocks(workPath) {
  const gitFolder = join(workPath, ".git");
  for (const name of existsSync(gitFolder) ? readdirSync(gitFolder) : []) {
    if (name.endsWith(".lock")) {
      try {
        unlinkSync(join(gitFolder, name));
      } catch {}
    }
  }
}

/** Makes the work clone exactly `origin/<mainBranch>` (ignored files, such as `target/`, stay). */
export function resetToMain(workPath, mainBranch) {
  removeStaleGitLocks(workPath);
  git(["fetch", "--quiet", "origin"], workPath);
  git(["merge", "--abort"], workPath, { allowFail: true }); // a merge a crashed cycle left half done
  git(["checkout", "--quiet", "--force", "--detach", `origin/${mainBranch}`], workPath);
  resetHardWithRetries(workPath, mainBranch);
  git(["clean", "--quiet", "-fd"], workPath);
}

/**
 * `git reset --hard`, tried a few times: on Windows a process of the previous check (a browser, a server)
 * can hold a file for a moment after it ends, and the reset fails once with no message (seen 2026-12-09).
 */
function resetHardWithRetries(workPath, mainBranch) {
  for (let attempt = 1; ; attempt += 1) {
    const { ok, error } = git(["reset", "--quiet", "--hard", `origin/${mainBranch}`], workPath, { allowFail: true });
    if (ok) return;
    if (attempt === RESET_ATTEMPTS) {
      throw new Error(`git reset --hard origin/${mainBranch} failed ${RESET_ATTEMPTS} times in ${workPath} (a process may hold a file there): ${error || "no message"}`);
    }
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, RESET_RETRY_MS);
  }
}

/** Fetches a submission's commit from the submitter's repository. Returns `{ ok, error }`. */
export function fetchSubmission(workPath, entry) {
  const ref = submissionRef(entry.id);
  const { ok, error } = git(["fetch", "--quiet", entry.repoPath, `+${ref}:${ref}`], workPath, { allowFail: true });
  return { ok, error };
}

/**
 * Merges the submissions onto the current commit, in order. A submission that does not merge cleanly
 * is left out (the merge is aborted) and reported in `conflicts`; the others are in `merged`.
 */
export function mergeSubmissions(workPath, entries) {
  const merged = [];
  const conflicts = [];
  for (const entry of entries) {
    const { ok, error } = git(["merge", "--quiet", "--no-edit", submissionRef(entry.id)], workPath, { allowFail: true });
    if (ok) {
      merged.push(entry);
      continue;
    }
    // Only files with unmerged entries are a real conflict. Any other merge failure means the clone is in a
    // bad state: that is the queue's problem, never reported as the submitter's conflict (seen 2026-12-09).
    const unmerged = git(["diff", "--name-only", "--diff-filter=U"], workPath, { allowFail: true }).output;
    git(["merge", "--abort"], workPath, { allowFail: true });
    if (!unmerged) throw new Error(`git merge of ${submissionRef(entry.id)} failed without a conflict in ${workPath}: ${error || "no message"}`);
    conflicts.push(entry);
  }
  refreshStaleLineEndings(workPath);
  return { merged, conflicts };
}

/**
 * Checks out again every file that is CRLF on disk although its attributes say `eol=lf` (migration task Q3).
 * Git never rewrites an unchanged file, so a clone made before a repository's `.gitattributes` kept CRLF, and
 * the check saw other bytes than a fresh checkout. Costs nothing once the clone is LF.
 */
export function refreshStaleLineEndings(workPath) {
  const stale = git(["ls-files", "--eol", "-z"], workPath).output
    .split("\0")
    .filter((line) => /^i\/lf\s+w\/(crlf|mixed)\s+attr\/.*eol=lf/.test(line))
    .map((line) => line.slice(line.indexOf("\t") + 1));
  if (stale.length === 0) return;
  for (const file of stale) rmSync(join(workPath, file), { force: true });
  git(["reset", "--quiet", "--hard", "HEAD"], workPath);
}

/**
 * Throws unless every submission's commit is in the work clone's current commit. The runner calls it
 * after every merge it relies on: a check that ran on a tree without the submitted commits proves nothing
 * (found 2026-12-09: a batch "passed" on plain origin/main because its second merge silently did not happen).
 */
export function assertSubmissionsContained(workPath, entries) {
  for (const entry of entries) {
    const { ok } = git(["merge-base", "--is-ancestor", entry.commit, "HEAD"], workPath, { allowFail: true });
    if (!ok) throw new Error(`commit ${entry.commit} of ${entry.label} is not in the tested tree in ${workPath}: the merge did not take effect`);
  }
}

/** The commit the work clone is on. */
export function headCommit(workPath) {
  return git(["rev-parse", "HEAD"], workPath).output;
}

/** Pushes the work clone's commit to `origin/<mainBranch>` (never forced). Returns `{ ok, error }`. */
export function pushToMain(workPath, mainBranch) {
  const { ok, error } = git(["push", "--quiet", "origin", `HEAD:${mainBranch}`], workPath, { allowFail: true });
  return { ok, error };
}

/** Deletes a submission's ref in the submitter's repository (it is no longer needed). */
export function dropSubmissionRef(entry) {
  git(["update-ref", "-d", submissionRef(entry.id)], entry.repoPath, { allowFail: true });
}
