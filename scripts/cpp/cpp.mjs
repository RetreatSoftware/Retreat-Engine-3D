#!/usr/bin/env node
// The one way to build, test, format and lint the C++ code. Sets up the pinned toolchain first.
//
//   node scripts/cpp/cpp.mjs build <preset>        configure and build (engine/CMakePresets.json)
//   node scripts/cpp/cpp.mjs test <preset>         configure, build, ctest
//   node scripts/cpp/cpp.mjs test-changed [<base>]  native-debug: only the tests a change since <base>
//                                                  (default origin/main) can reach; nothing without C++ changes
//   node scripts/cpp/cpp.mjs format | format-check
//   node scripts/cpp/cpp.mjs tidy                  clang-tidy over every C++ source (configures native-debug)
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";

import { changedFiles, DEFAULT_BASE } from "../checks/timing_selection.mjs";
import { cppChanges, readTargets, requestTargetGraph, selectTests } from "./changed_tests.mjs";

import { ENGINE_DIR, REPOSITORY_ROOT, buildEnvironment, probeToolchain, readPins, toolchainProblems } from "./toolchain.mjs";

const PRESETS = ["native-debug", "native-release", "native-asan", "web-dev", "web-release"];
// The folders that hold C++. Listed so tool downloads inside the checkout (CI's emsdk) are never scanned.
// The task that adds C++ elsewhere (spikes/) adds its folder here.
const CPP_ROOTS = ["engine"];
const USAGE = `usage: cpp.mjs build|test <${PRESETS.join("|")}> | test-changed [<base>] | format | format-check | tidy`;

function fail(message) {
  console.error(`cpp: ${message}`);
  process.exit(1);
}

const [command, preset] = process.argv.slice(2);

// Decided before the toolchain is touched: a Rust-only --fast check must not configure anything (a
// configure runs vcpkg, which waits for the PC's one install lock).
let changed = null;
if (command === "test-changed") {
  const found = changedFiles(REPOSITORY_ROOT, preset ?? DEFAULT_BASE);
  if (Array.isArray(found)) {
    changed = found;
    if (cppChanges(changed).length === 0) {
      console.log("cpp: no C++ change, no C++ test to run");
      process.exit(0);
    }
  } else console.log(`cpp: ${found.error}; running every test`);
}

const pins = readPins();
const problems = toolchainProblems(pins, probeToolchain(pins));
if (problems.length > 0) fail(problems.join("\ncpp: "));
const { env } = buildEnvironment(pins);

function run(command, args, cwd = ENGINE_DIR) {
  const result = spawnSync(command, args, { cwd, env, stdio: "inherit", windowsHide: true });
  if (result.status !== 0) fail(`${command} ${args.slice(0, 4).join(" ")} failed (exit ${result.status ?? result.error?.message})`);
}

/** Configures a preset when needed; from scratch when the toolchain or presets changed (CMake keeps the old ones). */
function configure(preset) {
  const buildDir = join(ENGINE_DIR, "build", preset);
  const stampFile = join(buildDir, "retreat_toolchain.json");
  const presetsHash = createHash("sha256").update(readFileSync(join(ENGINE_DIR, "CMakePresets.json"))).digest("hex");
  const stamp = JSON.stringify({ ...pins, llvm_root: env.RETREAT_LLVM_ROOT, presets: presetsHash });
  const configured = existsSync(join(buildDir, "build.ninja"));
  const current = existsSync(stampFile) && readFileSync(stampFile, "utf8") === stamp;
  if (configured && current) return;
  const query = requestTargetGraph(buildDir);
  mkdirSync(dirname(query), { recursive: true });
  writeFileSync(query, "");
  console.log(`cpp: configuring ${preset} (vcpkg installs here; it waits while another session's install holds the PC's lock)`);
  run("cmake", ["--preset", preset, ...(configured ? ["--fresh"] : [])]);
  mkdirSync(buildDir, { recursive: true });
  writeFileSync(stampFile, stamp);
}

function build(preset) {
  configure(preset);
  run("cmake", ["--build", "--preset", preset]);
}

/** Tracked and new C++ files with one of these extensions under CPP_ROOTS. */
function sources(extensions) {
  const patterns = CPP_ROOTS.flatMap((root) => extensions.map((extension) => `:(glob)${root}/**/*.${extension}`));
  const result = spawnSync("git", ["ls-files", "--cached", "--others", "--exclude-standard", "--", ...patterns], {
    cwd: REPOSITORY_ROOT,
    encoding: "utf8",
    windowsHide: true,
  });
  if (result.status !== 0) fail("git ls-files failed");
  return result.stdout.split("\n").filter((file) => file && existsSync(join(REPOSITORY_ROOT, file)));
}

/** The files native-debug compiles, as lower-case absolute paths. */
function compiledSources(databaseFile) {
  const entries = JSON.parse(readFileSync(databaseFile, "utf8"));
  return new Set(entries.map((entry) => resolve(entry.directory, entry.file).toLowerCase()));
}

const llvmBin = join(env.RETREAT_LLVM_ROOT, "bin");

if (command === "build" || command === "test") {
  if (!PRESETS.includes(preset)) fail(USAGE);
  build(preset);
  if (command === "test") run("ctest", ["--preset", preset]);
} else if (command === "test-changed") {
  configure("native-debug");
  const targets = readTargets(join(ENGINE_DIR, "build", "native-debug"));
  const selected = changed && targets ? selectTests(changed, targets) : { all: true };
  if (selected.all) {
    run("cmake", ["--build", "--preset", "native-debug"]);
    run("ctest", ["--preset", "native-debug"]);
  } else if (selected.tests.length === 0) {
    console.log("cpp: no test links the changed files");
  } else {
    console.log(`cpp: testing ${selected.tests.join(", ")}`);
    run("cmake", ["--build", "--preset", "native-debug", "--target", ...selected.tests]);
    run("ctest", ["--preset", "native-debug", "-R", `^(${selected.tests.join("|")})$`]);
  }
} else if (command === "format" || command === "format-check") {
  const mode = command === "format" ? ["-i"] : ["--dry-run", "--Werror"];
  run(join(llvmBin, "clang-format.exe"), [...mode, ...sources(["cpp", "hpp"])], REPOSITORY_ROOT);
} else if (command === "tidy") {
  // The compile database and the GoogleTest headers exist once native-debug is configured.
  configure("native-debug");
  const database = join(ENGINE_DIR, "build", "native-debug");
  const compiled = compiledSources(join(database, "compile_commands.json"));
  const all = sources(["cpp"]);
  const files = all.filter((file) => compiled.has(resolve(REPOSITORY_ROOT, file).toLowerCase()));
  // Web-only files (Emscripten headers) have no native compile entry. Named, so none is skipped silently.
  for (const file of all) if (!files.includes(file)) console.log(`cpp: tidy skips ${file} (not compiled natively)`);
  run(join(llvmBin, "clang-tidy.exe"), ["-p", database, "--quiet", ...files], REPOSITORY_ROOT);
} else {
  fail(USAGE);
}
