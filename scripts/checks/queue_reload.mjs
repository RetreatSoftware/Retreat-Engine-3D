// Keeps the queue runner's code current (decided 2026-12-13): the runner runs from a copy of `scripts/checks/`
// made when it started, and on a busy PC it never idles long enough to exit, so a check-tooling fix on
// `origin/main` did not reach it for hours. Between batches it compares its copy with `origin/main` of the
// engine's work clone and, when they differ, writes a new copy and hands the runner role to it.
// `queue_runner.mjs` calls this; engine `CLAUDE.md`, "Check queue".

import { existsSync, mkdirSync, readFileSync, readdirSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";

import { git } from "./queue_git.mjs";

const SCRIPTS = "scripts/checks";

/** The work clone whose `origin/main` holds the runner's own code (the engine's), or `null`. */
function engineClone(workRoot) {
  const names = existsSync(workRoot) ? readdirSync(workRoot) : [];
  const holdsRunner = (path) => existsSync(join(path, ".git")) && git(["cat-file", "-e", `origin/main:${SCRIPTS}/queue_runner.mjs`], path, { allowFail: true }).ok;
  return names.map((name) => join(workRoot, name)).find(holdsRunner) ?? null;
}

const sameText = (a, b) => a.replace(/\r\n/g, "\n").trimEnd() === b.replace(/\r\n/g, "\n").trimEnd();

/**
 * The files of `origin/main:scripts/checks` (relative path -> text) when they differ from the copy in
 * `codeFolder`, else `null`. Also `null` when there is no engine clone or the fetch fails: the runner then
 * keeps its code and asks again before the next batch.
 */
export function newerCheckScripts(workRoot, codeFolder) {
  const clone = engineClone(workRoot);
  if (!clone || !git(["fetch", "--quiet", "origin"], clone, { allowFail: true }).ok) return null;
  const names = git(["ls-tree", "-r", "--name-only", `origin/main:${SCRIPTS}`], clone).output.split("\n").filter(Boolean);
  const files = new Map(names.map((name) => [name, git(["show", `origin/main:${SCRIPTS}/${name}`], clone).output]));
  const differs = [...files].some(([name, text]) => {
    const own = join(codeFolder, name);
    return !existsSync(own) || !sameText(readFileSync(own, "utf8"), text);
  });
  return differs ? files : null;
}

/** Writes the files into `folder` (created) and returns it. */
export function writeCheckScripts(files, folder) {
  for (const [name, text] of files) {
    mkdirSync(dirname(join(folder, name)), { recursive: true });
    writeFileSync(join(folder, name), `${text}\n`);
  }
  return folder;
}
