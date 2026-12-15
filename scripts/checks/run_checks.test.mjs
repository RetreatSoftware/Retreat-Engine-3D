// node --test scripts/checks/
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";

import { defaultNativeJobs, describeExit, failureNote, parseCheckArguments, runChecks } from "./run_checks.mjs";

// Its gates are timing-based sleepers: keep them at normal priority (see gate_priority.mjs).
process.env.RETREAT_GATE_PRIORITY = "off";

test("options: fast with verify names and test arguments; mistakes are refused", () => {
  const options = parseCheckArguments(["--fast", "--verify", "outfit,verify:audio", "--", "-p", "retreat_engine", "art_zones"]);
  assert.equal(options.fast, true);
  assert.deepEqual(options.verify, ["verify:outfit", "verify:audio"]);
  assert.deepEqual(options.passedArgs, ["-p", "retreat_engine", "art_zones"]);
  assert.deepEqual(parseCheckArguments(["--only", "browser:,fmt"]).only, ["browser:", "fmt"]);
  assert.equal(parseCheckArguments(["--jobs-native", "6"]).jobsNative, 6);
  assert.throws(() => parseCheckArguments(["--verify", "outfit"]), /--verify goes with --fast/);
  assert.throws(() => parseCheckArguments(["--", "-p", "x"]), /arguments after -- go with --fast/);
  assert.throws(() => parseCheckArguments(["--jobs-native", "0"]), /at least 1/);
  assert.throws(() => parseCheckArguments(["--only"]), /--only needs a value/);
  assert.throws(() => parseCheckArguments(["--fats"]), /unknown option --fats/);
  assert.equal(parseCheckArguments([]).timing, "auto");
  assert.equal(parseCheckArguments([]).base, "origin/main");
  assert.equal(parseCheckArguments(["--timing", "all", "--base", "HEAD~2"]).timing, "all");
  assert.throws(() => parseCheckArguments(["--timing", "some"]), /--timing needs one of auto, all, none/);
  assert.equal(parseCheckArguments([]).risk, "high");
  assert.equal(parseCheckArguments(["--risk", "low"]).risk, "low");
  assert.throws(() => parseCheckArguments(["--risk", "none"]), /--risk needs one of low, medium, high/);
  assert.throws(() => parseCheckArguments(["--fast", "--risk", "low"]), /does not go with --fast or --only/);
});

test("the native lane default is a third of the hardware threads, at least one", () => {
  assert.equal(defaultNativeJobs(12), 4);
  assert.equal(defaultNativeJobs(2), 1);
});

/** A Node one-liner gate that sleeps `ms` and exits with `code`. */
const sleeper = (name, pool, ms, code = 0, extra = {}) => ({
  name,
  pool,
  run: ["node", "-e", `console.log("start " + Date.now()); setTimeout(() => { console.log("end " + Date.now()); console.log("${name} done"); process.exit(${code}); }, ${ms})`],
  ...extra,
});

test("a run: lanes in parallel, a failure named with its log, dependents and timing gates skipped", async () => {
  const root = mkdtempSync(join(tmpdir(), "retreat-run-checks-test-"));
  const lockDir = mkdtempSync(join(tmpdir(), "retreat-run-checks-lock-"));
  process.env.RETREAT_QUIET_PC_DIR = lockDir;
  const lines = [];
  const log = console.log;
  console.log = (line) => lines.push(line);
  try {
    const code = await runChecks({
      root,
      title: "t",
      argv: ["--jobs-native", "3"],
      entries: [
        sleeper("build", "cargo", 100),
        sleeper("verify:a", "native", 3000, 0, { needs: ["build"] }),
        sleeper("verify:b", "native", 3000, 0, { needs: ["build"] }),
        sleeper("verify:c", "native", 3000, 1, { needs: ["build"] }),
        sleeper("after_c", "native", 10, 0, { needs: ["verify:c"] }),
        sleeper("net:x", "timing", 10, 0, { needs: ["build"] }),
      ],
    });
    assert.equal(code, 1);
    // The three verify scripts ran at once: each started before any of them ended.
    const span = (name) => {
      const text = readFileSync(join(root, "target", "checks", `${name}.log`), "utf8");
      return [Number(/start (\d+)/.exec(text)[1]), Number(/end (\d+)/.exec(text)[1])];
    };
    const spans = ["verify-a", "verify-b", "verify-c"].map(span);
    const lastStart = Math.max(...spans.map((s) => s[0]));
    const firstEnd = Math.min(...spans.map((s) => s[1]));
    assert.ok(lastStart < firstEnd, `not parallel: ${JSON.stringify(spans)}`);
    const text = lines.join("\n");
    assert.match(text, /PASS verify:a/);
    assert.match(text, /FAIL verify:c .*: verify:c done \(log .*verify-c\.log\)/);
    assert.match(text, /SKIP after_c: needs verify:c, which failed/);
    assert.match(text, /SKIP net:x: an earlier gate failed/);
    assert.match(text, /FAILED verify:c/);
    const summary = readFileSync(join(root, "target", "checks", "summary.txt"), "utf8");
    assert.match(summary, /3 passed, 1 failed, 2 skipped/);
    const durations = JSON.parse(readFileSync(join(root, "target", "checks", "durations.json"), "utf8"));
    assert.ok("verify:a" in durations && !("verify:c" in durations));
  } finally {
    console.log = log;
    delete process.env.RETREAT_QUIET_PC_DIR;
    rmSync(root, { recursive: true, force: true });
    rmSync(lockDir, { recursive: true, force: true });
  }
});

test("timing gates run only when a changed file touches them; --timing all runs them anyway", async () => {
  const root = mkdtempSync(join(tmpdir(), "retreat-run-checks-git-"));
  const lockDir = mkdtempSync(join(tmpdir(), "retreat-run-checks-lock-"));
  process.env.RETREAT_QUIET_PC_DIR = lockDir;
  const git = (...args) => spawnSync("git", ["-c", "user.name=t", "-c", "user.email=t@t", ...args], { cwd: root, encoding: "utf8" });
  mkdirSync(join(root, "src", "net"), { recursive: true });
  writeFileSync(join(root, "src", "net", "a.rs"), "1");
  writeFileSync(join(root, ".gitignore"), "target/\n");
  git("init", "-q");
  git("add", ".");
  git("commit", "-q", "-m", "base");
  writeFileSync(join(root, "src", "net", "a.rs"), "2"); // uncommitted change
  const entries = [
    sleeper("fmt", "tool", 10),
    sleeper("net:x", "timing", 10, 0, { whenChanged: { paths: ["src/net/**"] } }),
    sleeper("load", "timing", 10, 0, { whenChanged: { paths: ["src/physics*.rs"] } }),
  ];
  const lines = [];
  const log = console.log;
  console.log = (line) => lines.push(line);
  try {
    assert.equal(await runChecks({ root, title: "t", argv: ["--base", "HEAD"], entries }), 0);
    let text = lines.join("\n");
    assert.match(text, /run {2}net:x: changed: src\/net\/a\.rs/);
    assert.match(text, /skip load: nothing it proves changed/);
    assert.match(text, /PASS net:x/);
    lines.length = 0;
    assert.equal(await runChecks({ root, title: "t", argv: ["--base", "HEAD", "--timing", "all"], entries }), 0);
    text = lines.join("\n");
    assert.match(text, /PASS load/);
  } finally {
    console.log = log;
    delete process.env.RETREAT_QUIET_PC_DIR;
    rmSync(root, { recursive: true, force: true });
    rmSync(lockDir, { recursive: true, force: true });
  }
});

test("a failed gate's line says how the process ended, not only its last log line", () => {
  assert.equal(describeExit(1, null), "exit code 1");
  assert.equal(describeExit(3221225477, null), "exit code 3221225477 (0xC0000005)");
  assert.equal(describeExit(null, "SIGKILL"), "killed by signal SIGKILL");
  assert.equal(describeExit(null, null), "ended without an exit code");
  assert.equal(failureNote(1, null, "INFO snapshot `x` stored"), "exit code 1; last log line: INFO snapshot `x` stored");
});
