import assert from "node:assert/strict";
import { test } from "node:test";

import { filesThatTouch, pathMatches, timingDecision } from "./timing_selection.mjs";

test("path patterns: ** spans folders, * stays in one name, the rest is literal", () => {
  assert.ok(pathMatches("crates/retreat_engine/src/net/server.rs", "crates/retreat_engine/src/net/**"));
  assert.ok(pathMatches("crates/retreat_engine/src/net/a/b.rs", "crates/retreat_engine/src/net/**"));
  assert.ok(!pathMatches("crates/retreat_engine/src/network.rs", "crates/retreat_engine/src/net/**"));
  assert.ok(pathMatches("src/physics_queries.rs", "src/physics*.rs"));
  assert.ok(!pathMatches("src/sub/physics.rs", "src/physics*.rs"));
  assert.ok(pathMatches("Cargo.lock", "Cargo.lock"));
  assert.ok(!pathMatches("Cargo.lockx", "Cargo.lock"));
  assert.ok(pathMatches("a/b/c.cmds", "**/*.cmds"));
  assert.ok(pathMatches("c.cmds", "**/*.cmds"));
});

test("except takes files out of a rule", () => {
  const rule = { paths: ["sandbox/**"], except: ["sandbox/assets/**"] };
  assert.deepEqual(filesThatTouch(rule, ["sandbox/src/main.rs", "sandbox/assets/x.png", "README.md"]), ["sandbox/src/main.rs"]);
});

test("a timing gate runs when a changed file touches it, and says which", () => {
  const gate = { name: "net:boxes", pool: "timing", whenChanged: { paths: ["src/net/**"], except: [] }, skipUnless: null };
  const run = timingDecision(gate, ["src/net/a.rs", "src/net/b.rs", "src/net/c.rs", "src/net/d.rs", "docs/x.md"], "auto");
  assert.equal(run.run, true);
  assert.equal(run.reason, "changed: src/net/a.rs, src/net/b.rs, src/net/c.rs and 1 more");
  const skip = timingDecision(gate, ["docs/x.md"], "auto");
  assert.equal(skip.run, false);
  assert.equal(skip.reason, "nothing it proves changed (none of 1 changed files is under its whenChanged paths)");
});

test("--timing all and none override, unknown changes never skip, gates without a rule run", () => {
  const gate = { name: "net:boxes", pool: "timing", whenChanged: { paths: ["src/net/**"], except: [] }, skipUnless: null };
  assert.deepEqual(timingDecision(gate, [], "all"), { run: true, reason: "--timing all" });
  assert.equal(timingDecision(gate, ["src/net/a.rs"], "none").run, false);
  assert.equal(timingDecision(gate, { error: "no origin/main" }, "auto").run, true);
  assert.equal(timingDecision({ name: "load", pool: "timing", whenChanged: null, skipUnless: null }, [], "auto").run, true);
  assert.equal(timingDecision({ name: "x", pool: "timing", whenChanged: null, skipUnless: { run: ["a"] } }, [], "auto").reason, "decided by its own rule");
});
