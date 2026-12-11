#!/usr/bin/env node
// Checks that this machine has the pinned C++ toolchain (engine/toolchain.json); says what to install.
//   node scripts/cpp/check_toolchain.mjs
import { probeToolchain, readPins, toolchainProblems } from "./toolchain.mjs";

const pins = readPins();
const found = probeToolchain(pins);
const problems = toolchainProblems(pins, found);
for (const problem of problems) console.error(`check_toolchain: ${problem}`);
if (problems.length > 0) process.exit(1);
console.log(`check_toolchain: OK (LLVM ${pins.llvm}, MSVC ${pins.msvc_toolset}, CMake ${pins.cmake}, ` +
  `Ninja ${pins.ninja}, emsdk ${pins.emsdk}, sccache ${pins.sccache}, vcpkg ${pins.vcpkg_commit.slice(0, 12)})`);
