// End to end: real git repositories in a temp folder (a bare "origin" and one clone per session), the real
// submit and runner code, and a tiny check command that fails when a file `bad.txt` exists (and, when
// QUEUE_TEST_ARGS_FILE is set, appends its arguments there, so a test sees the risk it was run at).
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { removeBrowserProfile } from "../web/browser_profiles.mjs";
import { pathToFileURL } from "node:url";
import { test } from "node:test";

import { batchRisk, checkCommandForRisk, enqueue, listPending, liveRunnerPid, readResult, workFolder } from "./check_queue.mjs";
import { assertSubmissionsContained } from "./queue_git.mjs";
import { handOver, processQueue, processQueueSafely, runCheck } from "./queue_runner.mjs";
import { copyRunnerCode, submitHead } from "./queue_submit.mjs";

const git = (cwd, ...args) => {
  const result = spawnSync("git", args, { cwd, encoding: "utf8" });
  assert.equal(result.status, 0, `git ${args.join(" ")}: ${result.stderr}`);
  return result.stdout.trim();
};

const CHECK = "node check.mjs";
const quiet = () => {};

/** An origin with a check script, and `names.length` session clones of it. */
function makeWorld(names) {
  const root = mkdtempSync(join(tmpdir(), "retreat-queue-e2e-"));
  const origin = join(root, "origin.git");
  git(root, "init", "--quiet", "--bare", "-b", "main", origin);
  const seed = join(root, "seed");
  git(root, "clone", "--quiet", origin, seed);
  writeFileSync(
    join(seed, "check.mjs"),
    'import { appendFileSync, existsSync } from "node:fs";\n' +
      'if (process.env.QUEUE_TEST_ARGS_FILE) appendFileSync(process.env.QUEUE_TEST_ARGS_FILE, `[${process.argv.slice(2).join(" ")}]\\n`);\n' +
      'process.exit(existsSync("bad.txt") ? 1 : 0);\n',
  );
  writeFileSync(join(seed, "shared.txt"), "line\n");
  for (const [key, value] of [["user.name", "t"], ["user.email", "t@t"]]) git(seed, "config", key, value);
  git(seed, "add", "-A");
  git(seed, "commit", "--quiet", "-m", "seed");
  git(seed, "push", "--quiet", "origin", "HEAD:main");
  const sessions = Object.fromEntries(
    names.map((name) => {
      const path = join(root, name);
      git(root, "clone", "--quiet", origin, path);
      for (const [key, value] of [["user.name", name], ["user.email", `${name}@t`]]) git(path, "config", key, value);
      return [name, path];
    }),
  );
  return { root, origin, folder: join(root, "queue"), sessions };
}

/** A session commits `file` with `text` and submits at `risk`. Returns the submission id. */
function commitAndSubmit(world, name, file, text, risk = "high") {
  const path = world.sessions[name];
  writeFileSync(join(path, file), text);
  git(path, "add", "-A");
  git(path, "commit", "--quiet", "-m", `${name} adds ${file}`);
  return submitHead(path, risk, world.folder).id;
}

const originFiles = (world) => git(world.origin, "ls-tree", "-r", "--name-only", "main").split("\n");

test("a runner hands over once when origin/main has other check scripts", () => {
  const world = makeWorld(["a"]);
  try {
    const seed = join(world.root, "seed");
    const push = (text) => {
      mkdirSync(join(seed, "scripts", "checks", "template"), { recursive: true });
      writeFileSync(join(seed, "scripts", "checks", "queue_runner.mjs"), text);
      writeFileSync(join(seed, "scripts", "checks", "template", "all.mjs"), "t\n");
      git(seed, "add", "-A");
      git(seed, "commit", "--quiet", "-m", "checks");
      git(seed, "push", "--quiet", "origin", "HEAD:main");
    };
    push("one\n");
    commitAndSubmit(world, "a", "a.txt", "a\n");
    git(world.root, "clone", "--quiet", world.origin, join(workFolder(world.folder), "engine"));
    const code = join(world.root, "code");
    mkdirSync(join(code, "template"), { recursive: true });
    writeFileSync(join(code, "queue_runner.mjs"), "one\r\n"); // line endings alone are no change
    writeFileSync(join(code, "template", "all.mjs"), "t\n");
    const started = [];
    const lines = [];
    const run = (codeFolder) => handOver({ folder: world.folder, codeFolder, start: (next) => (started.push(next), process.pid), log: (line) => lines.push(line) });
    assert.equal(run(code), false);
    push("two\n");
    assert.equal(run(code), true);
    assert.equal(readFileSync(join(started[0], "queue_runner.mjs"), "utf8"), "two\n");
    assert.equal(lines.length, 1);
    assert.equal(liveRunnerPid(world.folder), process.pid);
    assert.equal(run(started[0]), false, "the new copy does not hand over again");
  } finally {
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("two good submissions are tested once together and both reach origin/main", async () => {
  const world = makeWorld(["a", "b"]);
  try {
    const a = commitAndSubmit(world, "a", "a.txt", "a\n");
    const b = commitAndSubmit(world, "b", "b.txt", "b\n");
    assert.equal(await processQueue({ folder: world.folder, checkCommand: CHECK, log: quiet }), true);
    for (const id of [a, b]) assert.equal(readResult(id, world.folder).status, "pass");
    assert.deepEqual(originFiles(world).filter((file) => file.endsWith("a.txt") || file.endsWith("b.txt")).sort(), ["a.txt", "b.txt"]);
    assert.equal(listPending(world.folder).length, 0);
    assert.equal(await processQueue({ folder: world.folder, checkCommand: CHECK, log: quiet }), false, "an empty queue does nothing");
  } finally {
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("a submission that breaks the check fails alone; the others before it pass and the ones after it run next", async () => {
  const world = makeWorld(["a", "b", "c"]);
  try {
    const a = commitAndSubmit(world, "a", "a.txt", "a\n");
    const b = commitAndSubmit(world, "b", "bad.txt", "breaks the check\n");
    const c = commitAndSubmit(world, "c", "c.txt", "c\n");
    await processQueue({ folder: world.folder, checkCommand: CHECK, log: quiet });
    assert.equal(readResult(a, world.folder).status, "pass");
    const failed = readResult(b, world.folder);
    assert.equal(failed.status, "fail");
    assert.ok(existsSync(failed.log), "the failing run's log is named");
    assert.equal(readResult(c, world.folder).status, "waiting", "the one after the culprit waits for the next batch");
    assert.ok(!originFiles(world).includes("bad.txt"), "the culprit never reaches origin/main");
    await processQueue({ folder: world.folder, checkCommand: CHECK, log: quiet });
    assert.equal(readResult(c, world.folder).status, "pass");
    assert.ok(originFiles(world).includes("a.txt") && originFiles(world).includes("c.txt"));
  } finally {
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("two submissions that edit the same line: the second fails with a rebase instruction, the first passes", async () => {
  const world = makeWorld(["a", "b"]);
  try {
    const a = commitAndSubmit(world, "a", "shared.txt", "from a\n");
    const b = commitAndSubmit(world, "b", "shared.txt", "from b\n");
    await processQueue({ folder: world.folder, checkCommand: CHECK, log: quiet });
    assert.equal(readResult(a, world.folder).status, "pass");
    const failed = readResult(b, world.folder);
    assert.equal(failed.status, "fail");
    assert.match(failed.note, /rebase on origin\/main/);
    assert.equal(git(world.origin, "show", "main:shared.txt"), "from a");
  } finally {
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("a batch is checked at its highest risk; high adds no option, so older runners still work", async () => {
  assert.equal(batchRisk([{ risk: "low" }, { risk: "medium" }, { risk: "low" }]), "medium");
  assert.equal(batchRisk([{ risk: "low" }, {}]), "high", "a submission from before risks counts as high");
  assert.equal(checkCommandForRisk("node scripts/verify/all.mjs", "high"), "node scripts/verify/all.mjs");
  assert.equal(checkCommandForRisk("node scripts/verify/all.mjs", "low"), "node scripts/verify/all.mjs --risk low");
  const world = makeWorld(["a", "b"]);
  const argsFile = join(world.root, "check-args.txt");
  process.env.QUEUE_TEST_ARGS_FILE = argsFile;
  try {
    const a = commitAndSubmit(world, "a", "a.txt", "a\n", "low");
    const b = commitAndSubmit(world, "b", "b.txt", "b\n", "medium");
    await processQueue({ folder: world.folder, checkCommand: CHECK, log: quiet });
    assert.equal(readFileSync(argsFile, "utf8"), "[--risk medium]\n", "one run, at the batch's highest risk");
    for (const id of [a, b]) assert.match(readResult(id, world.folder).note, /^medium-risk check passed/);
  } finally {
    delete process.env.QUEUE_TEST_ARGS_FILE;
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("a submission without a risk level is refused, naming the rubric", () => {
  const world = makeWorld(["a"]);
  try {
    assert.throws(() => submitHead(world.sessions.a, undefined, world.folder), /--risk low\|medium\|high is required/);
  } finally {
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("submitting with uncommitted changes to tracked files is refused, naming what to do", () => {
  const world = makeWorld(["a"]);
  try {
    writeFileSync(join(world.sessions.a, "shared.txt"), "edited, not committed\n");
    assert.throws(() => submitHead(world.sessions.a, "low", world.folder), /uncommitted changes to tracked files; commit them first/);
    assert.equal(readFileSync(join(world.sessions.a, "shared.txt"), "utf8"), "edited, not committed\n");
  } finally {
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("an error in the queue itself waits and retries, then fails naming the queue, never as a conflict", async () => {
  const world = makeWorld(["a"]);
  try {
    // A submission whose origin cannot be cloned: the runner's own git step fails.
    enqueue({ id: "01-broken", repoPath: world.sessions.a, originUrl: join(world.root, "does-not-exist.git"), commit: "x", label: "broken" }, world.folder);
    const infra = new Map();
    const options = { folder: world.folder, checkCommand: CHECK, log: quiet, infra };
    await processQueueSafely(options);
    assert.equal(readResult("01-broken", world.folder).status, "waiting");
    assert.match(readResult("01-broken", world.folder).note, /queue error 1 of 3/);
    await processQueueSafely(options);
    await processQueueSafely(options);
    const failed = readResult("01-broken", world.folder);
    assert.equal(failed.status, "fail");
    assert.match(failed.note, /queue infrastructure error, not a problem of your commit/);
    assert.equal(listPending(world.folder).length, 0);
  } finally {
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("a tree that lacks a submitted commit is refused before it can pass", () => {
  const world = makeWorld(["a"]);
  try {
    const path = world.sessions.a;
    const base = git(path, "rev-parse", "HEAD");
    writeFileSync(join(path, "a.txt"), "a\n");
    git(path, "add", "-A");
    git(path, "commit", "--quiet", "-m", "a");
    const commit = git(path, "rev-parse", "HEAD");
    git(path, "checkout", "--quiet", "--detach", base); // the tested tree: without the commit
    assert.throws(() => assertSubmissionsContained(path, [{ commit, label: "a" }]), /is not in the tested tree/);
    git(path, "checkout", "--quiet", "--detach", commit);
    assert.doesNotThrow(() => assertSubmissionsContained(path, [{ commit, label: "a" }]));
  } finally {
    rmSync(world.root, { recursive: true, force: true });
  }
});

test("a check that outlives its time is ended and blames no commit", async () => {
  const folder = mkdtempSync(join(tmpdir(), "retreat-queue-timeout-"));
  try {
    const sleeper = `"${process.execPath}" -e "setInterval(() => {}, 1000)"`;
    await assert.rejects(runCheck(folder, sleeper, join(folder, "log"), 500), /was ended/);
  } finally {
    // Fails while the ended check still holds the folder, so this proves its whole tree is gone.
    assert.equal(removeBrowserProfile(folder), true);
  }
});

test("the runner starts from a copy of the check scripts that loads by itself", async () => {
  const folder = mkdtempSync(join(tmpdir(), "retreat-queue-code-"));
  try {
    const runner = copyRunnerCode(folder);
    const second = copyRunnerCode(folder); // another starter must leave the first copy alone
    assert.ok(existsSync(runner) && existsSync(second));
    const loaded = spawnSync(process.execPath, ["-e", `import(${JSON.stringify(pathToFileURL(runner).href)}).then(() => import(${JSON.stringify(pathToFileURL(join(dirname(runner), "run_checks.mjs")).href)}))`], { cwd: folder, encoding: "utf8" });
    assert.equal(loaded.status, 0, loaded.stderr);
  } finally {
    removeBrowserProfile(folder);
  }
});
