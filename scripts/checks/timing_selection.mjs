// Which timing gates (network, full loop, load: real-time checks, served first by CPU priority) run
// this time. The user's rule (2026-12-08, root CLAUDE.md "When to run which checks"): a timing check
// runs only when the change can affect what it proves. Each repository lists, per timing gate, the
// paths that can (`whenChanged` in its `scripts/verify/all.mjs`: the one place for that mapping); the
// runner compares them with the files changed against the base (`--base`, default origin/main:
// committed since the merge base, uncommitted and untracked files). Pure except `changedFiles`.
//
//   --timing auto   (default) by what changed
//   --timing all    every timing gate, whatever changed
//   --timing none   no timing gate (say so in the report)

import { spawnSync } from "node:child_process";

export const TIMING_MODES = ["auto", "all", "none"];
export const DEFAULT_BASE = "origin/main";
const NAMED_FILES = 3;

/**
 * True when a repository path (forward slashes) matches a pattern: `**` any run of folders (also
 * none), `*` any characters within one name, everything else literal. `src/net/**` matches every
 * file below `src/net`; `src/physics*.rs` matches `src/physics.rs` and `src/physics_queries.rs`.
 */
export function pathMatches(path, pattern) {
  let expression = "";
  for (let index = 0; index < pattern.length; index += 1) {
    const char = pattern[index];
    if (char === "*" && pattern[index + 1] === "*") {
      const slash = pattern[index + 2] === "/";
      expression += slash ? "(?:.*/)?" : ".*";
      index += slash ? 2 : 1;
    } else if (char === "*") expression += "[^/]*";
    else expression += char.replace(/[.+?^${}()|[\]\\]/g, "\\$&");
  }
  return new RegExp(`^${expression}$`).test(path);
}

/** The changed files a gate's `whenChanged` rule picks: matching a path pattern and no `except`. */
export function filesThatTouch(rule, changed) {
  return changed.filter((path) => rule.paths.some((pattern) => pathMatches(path, pattern)) && !rule.except.some((pattern) => pathMatches(path, pattern)));
}

function nameFew(files) {
  const named = files.slice(0, NAMED_FILES).join(", ");
  return files.length > NAMED_FILES ? `${named} and ${files.length - NAMED_FILES} more` : named;
}

/**
 * Whether one timing gate runs: `{ run, reason }`. `changed` is the list of changed files, or
 * `{ error }` when git could not tell (then every gate with a rule runs: never skip on doubt).
 * A gate without `whenChanged` runs in auto mode (its own `skipUnless`, if any, decides later).
 */
export function timingDecision(gate, changed, mode) {
  if (mode === "all") return { run: true, reason: "--timing all" };
  if (mode === "none") return { run: false, reason: "--timing none: no timing gate this run" };
  if (!gate.whenChanged) return { run: true, reason: gate.skipUnless ? "decided by its own rule" : "no path rule: always runs" };
  if (!Array.isArray(changed)) return { run: true, reason: `changed files unknown (${changed.error}), so it runs` };
  const touching = filesThatTouch(gate.whenChanged, changed);
  if (touching.length > 0) return { run: true, reason: `changed: ${nameFew(touching)}` };
  return { run: false, reason: `nothing it proves changed (none of ${changed.length} changed files is under its whenChanged paths)` };
}

/** Files changed against `base`: committed since the merge base, uncommitted, untracked. A rename lists both paths. */
export function changedFiles(root, base) {
  const git = (...args) => spawnSync("git", args, { cwd: root, encoding: "utf8", maxBuffer: 64 * 1024 * 1024, windowsHide: true });
  const mergeBase = git("merge-base", "HEAD", base);
  if (mergeBase.status !== 0) return { error: `git merge-base HEAD ${base} failed: ${(mergeBase.stderr || "").trim()}` };
  const diff = git("diff", "--name-only", "--no-renames", mergeBase.stdout.trim());
  const untracked = git("ls-files", "--others", "--exclude-standard");
  if (diff.status !== 0 || untracked.status !== 0) return { error: `git diff against ${base} failed: ${(diff.stderr || untracked.stderr || "").trim()}` };
  const lines = (text) => text.split("\n").map((line) => line.trim()).filter(Boolean);
  return [...new Set([...lines(diff.stdout), ...lines(untracked.stdout)])].sort();
}
