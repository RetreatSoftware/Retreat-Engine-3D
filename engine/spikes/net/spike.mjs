#!/usr/bin/env node
// Builds the transport spike (native release and web) with the pinned toolchain into engine/spikes/net/build.
//   node engine/spikes/net/spike.mjs [native|web]
import { spawnSync } from "node:child_process";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

import { pathToFileURL } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
// The toolchain files live in Retreat-CoreSDK/cpp (task C1): point RETREAT_CORESDK_DIR at a CoreSDK checkout.
const coresdk = process.env.RETREAT_CORESDK_DIR;
if (!coresdk) {
  console.error("spike.mjs: set RETREAT_CORESDK_DIR to a Retreat-CoreSDK checkout (its cpp/ folder holds the toolchain files)");
  process.exit(1);
}
const shared = join(coresdk, "cpp");
const { buildEnvironment, probeToolchain, readPins, toolchainProblems } = await import(pathToFileURL(join(shared, "tools", "toolchain.mjs")).href);
const pins = readPins(shared);
const problems = toolchainProblems(pins, probeToolchain(pins));
if (problems.length > 0) {
  console.error(problems.join("\n"));
  process.exit(1);
}
const { env } = buildEnvironment(pins);
env.RETREAT_CORESDK_CPP = shared.replaceAll("\\", "/");

function run(args) {
  const result = spawnSync("cmake", args, { cwd: here, env, stdio: "inherit", windowsHide: true });
  if (result.status !== 0) process.exit(result.status ?? 1);
}

const common = [
  "-G", "Ninja",
  `-DCMAKE_TOOLCHAIN_FILE=${env.VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake`,
  `-DVCPKG_OVERLAY_TRIPLETS=${shared}/cmake/triplets`,
  "-DVCPKG_HOST_TRIPLET=x64-windows-static-release",
  "-DCMAKE_CXX_COMPILER_LAUNCHER=sccache",
  "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF",
];
const flavours = {
  native: [
    `-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=${shared}/cmake/toolchains/clang-cl.cmake`,
    "-DVCPKG_TARGET_TRIPLET=x64-windows-static-release",
    "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded",
    "-DCMAKE_BUILD_TYPE=Release",
  ],
  web: [
    `-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=${env.EMSDK}/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake`,
    "-DVCPKG_TARGET_TRIPLET=wasm32-emscripten-retreat",
    "-DCMAKE_BUILD_TYPE=MinSizeRel",
  ],
};
for (const [name, args] of Object.entries(flavours)) {
  if (process.argv[2] && process.argv[2] !== name) continue;
  run(["-S", ".", "-B", `build/${name}`, `-DVCPKG_INSTALLED_DIR=${here}/build/vcpkg_installed/${name}`, ...common, ...args]);
  run(["--build", `build/${name}`]);
}
