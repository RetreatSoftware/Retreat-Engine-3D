// node --test scripts/checks/rust_inputs.test.mjs
import assert from "node:assert/strict";
import { readdirSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";

import { expandGateList } from "./gate_list.mjs";
import { isRustInput, rustDecision, rustGatesToSkip } from "./rust_inputs.mjs";

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "..", "..");

const CPP_ONLY = [
  "CLAUDE.md",
  "engine/CMakeLists.txt",
  "engine/retreat_engine_net/src/wire.cpp",
  "engine/coresdk.pin",
  "cpp/retreat_coresdk_math/src/trig.cpp",
  "scripts/cpp/cpp.mjs",
  "scripts/verify/cpp_render.cmds",
  "scripts/verify/cpp_lists.mjs",
  "scripts/verify/cpp_net_game/walkers/server.cmds",
  "scripts/verify/cpp_net_movement/scenarios.json",
  "scripts/verify/net_proxy.mjs",
  "scripts/checks/cpp_gates.mjs",
  "web/index_cpp.html",
  ".clang-tidy",
  ".github/workflows/ci.yml",
  "migration/reference/values/nav_grid.json",
];

const RUST_INPUTS = [
  "crates/retreat_engine/src/lib.rs",
  "engine/anything.rs",
  "Cargo.toml",
  "Cargo.lock",
  "crates/retreat_engine/Cargo.toml",
  "rust-toolchain.toml",
  ".cargo/config.toml",
  "sandbox/assets/models/Fox.glb",
  "docs/monsters/giant_rat/model.md",
  "scripts/verify/physics_boxes.cmds",
  "scripts/verify/network/run.mjs",
  "scripts/verify/hot_reload_texture.sh",
  "scripts/verify/all.mjs",
  "scripts/web/build_web.mjs",
  "scripts/web/run_in_browser.mjs",
  "scripts/checks/run_checks.mjs",
  "scripts/checks/rust_inputs.mjs",
  "web/index.html",
  "web/asset_cache.js",
  ".gitattributes",
  "a_new_folder/unknown.bin",
];

test("C++ paths, docs and tooling of the C++ build are not Rust inputs", () => {
  for (const path of CPP_ONLY) assert.equal(isRustInput(path), false, path);
});

test("Rust sources, manifests, what Rust gates read and unknown paths are Rust inputs", () => {
  for (const path of RUST_INPUTS) assert.equal(isRustInput(path), true, path);
});

test("the Rust gates run for a Rust input, an unknown change set or --rust all, else not", () => {
  assert.equal(rustDecision(CPP_ONLY, "auto", "origin/main").run, false);
  assert.match(rustDecision(CPP_ONLY, "auto", "origin/main").reason, /frozen.*origin\/main/);
  assert.equal(rustDecision([...CPP_ONLY, "Cargo.lock"], "auto", "origin/main").run, true);
  assert.equal(rustDecision({ error: "git failed" }, "auto", "origin/main").run, true);
  assert.equal(rustDecision(CPP_ONLY, "all", "origin/main").run, true);
});

const gate = (name, needs = []) => ({ name, needs });

test("only the named Rust gates are skipped; a requested one keeps what it needs", () => {
  const all = [gate("fmt"), gate("build"), gate("verify:a", ["build"]), gate("verify:b", ["build"]), gate("cpp_format")];
  const frozen = ["fmt", "build", "verify:"];
  assert.deepEqual(rustGatesToSkip(all, all, frozen), ["fmt", "build", "verify:a", "verify:b"]);
  assert.deepEqual(rustGatesToSkip(all, all, frozen, ["verify:a"]), ["fmt", "verify:b"]);
});

test("a misspelt Rust gate and a C++ gate needing a Rust gate are refused", () => {
  assert.throws(() => rustGatesToSkip([gate("fmt")], [], ["fnt"]), /no gate is called that/);
  assert.throws(() => rustGatesToSkip([gate("build"), gate("cpp_x", ["build"])], [], ["build"]), /needs the Rust gate/);
});

// Every gate of the engine is either Rust (skipped) or one of these, so a new gate is classified on purpose.
test("the engine's gate list splits into Rust gates and C++ or tool gates", async () => {
  const { ENGINE_GATES, ENGINE_RUST_GATES } = await import("../verify/all.mjs");
  const all = expandGateList(ENGINE_GATES, (dir) => readdirSync(join(ROOT, dir)));
  const skipped = new Set(rustGatesToSkip(all, all, ENGINE_RUST_GATES));
  const kept = all.map((each) => each.name).filter((name) => !skipped.has(name));
  assert.deepEqual(kept.filter((name) => !name.startsWith("cpp_") && name !== "node_tests"), []);
  assert.ok(!kept.includes("test") && skipped.has("net:boxes") && skipped.has("verify:outfit"));
});
