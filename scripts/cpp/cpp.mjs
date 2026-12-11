#!/usr/bin/env node
// The one way to build, test, format and lint the C++ code. Sets up the pinned toolchain first.
//
//   node scripts/cpp/cpp.mjs build <preset>        configure and build (engine/CMakePresets.json)
//   node scripts/cpp/cpp.mjs test <preset>         configure, build, ctest
//   node scripts/cpp/cpp.mjs format | format-check
//   node scripts/cpp/cpp.mjs tidy                  clang-tidy over every C++ source (configures native-debug)
import { spawnSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { ENGINE_DIR, REPOSITORY_ROOT, buildEnvironment, probeToolchain, readPins, toolchainProblems } from "./toolchain.mjs";

const PRESETS = ["native-debug", "native-release", "native-asan", "web-dev", "web-release"];
const USAGE = `usage: cpp.mjs build|test <${PRESETS.join("|")}> | format | format-check | tidy`;

function fail(message) {
  console.error(`cpp: ${message}`);
  process.exit(1);
}

const pins = readPins();
const problems = toolchainProblems(pins, probeToolchain(pins));
if (problems.length > 0) fail(problems.join("\ncpp: "));
const { env } = buildEnvironment(pins);

function run(command, args, cwd = ENGINE_DIR) {
  const result = spawnSync(command, args, { cwd, env, stdio: "inherit", windowsHide: true });
  if (result.status !== 0) fail(`${command} ${args.slice(0, 4).join(" ")} failed (exit ${result.status ?? result.error?.message})`);
}

/** Configures a preset; from scratch when the toolchain changed (CMake keeps the old compiler otherwise). */
function configure(preset) {
  const buildDir = join(ENGINE_DIR, "build", preset);
  const stampFile = join(buildDir, "retreat_toolchain.json");
  const stamp = JSON.stringify({ ...pins, llvm_root: env.RETREAT_LLVM_ROOT });
  const configured = existsSync(join(buildDir, "build.ninja"));
  const current = existsSync(stampFile) && readFileSync(stampFile, "utf8") === stamp;
  if (configured && current) return;
  run("cmake", ["--preset", preset, ...(configured ? ["--fresh"] : [])]);
  mkdirSync(buildDir, { recursive: true });
  writeFileSync(stampFile, stamp);
}

function build(preset) {
  configure(preset);
  run("cmake", ["--build", "--preset", preset]);
}

/** Tracked and new C++ files of the repository. */
function sources(patterns) {
  const result = spawnSync("git", ["ls-files", "--cached", "--others", "--exclude-standard", "--", ...patterns], {
    cwd: REPOSITORY_ROOT,
    encoding: "utf8",
    windowsHide: true,
  });
  if (result.status !== 0) fail("git ls-files failed");
  return result.stdout.split("\n").filter((file) => file && existsSync(join(REPOSITORY_ROOT, file)));
}

const [command, preset] = process.argv.slice(2);
const llvmBin = join(env.RETREAT_LLVM_ROOT, "bin");

if (command === "build" || command === "test") {
  if (!PRESETS.includes(preset)) fail(USAGE);
  build(preset);
  if (command === "test") run("ctest", ["--preset", preset]);
} else if (command === "format" || command === "format-check") {
  const mode = command === "format" ? ["-i"] : ["--dry-run", "--Werror"];
  run(join(llvmBin, "clang-format.exe"), [...mode, ...sources(["*.cpp", "*.hpp"])], REPOSITORY_ROOT);
} else if (command === "tidy") {
  // The compile database and the GoogleTest headers exist once native-debug is configured.
  configure("native-debug");
  run(join(llvmBin, "clang-tidy.exe"), ["-p", join(ENGINE_DIR, "build", "native-debug"), "--quiet", ...sources(["*.cpp"])], REPOSITORY_ROOT);
} else {
  fail(USAGE);
}
