// Finds the pinned C++ toolchain (engine/toolchain.json) and builds the environment cmake runs in.
// Used by cpp.mjs and check_toolchain.mjs. `toolchainProblems` is pure (toolchain.test.mjs).
//
// Locations: an environment variable wins, else the usual place. LLVM: RETREAT_LLVM_ROOT, else
// C:/retreat-tools/llvm-<version>. emsdk: EMSDK, else C:/emsdk. vcpkg: VCPKG_ROOT, else C:/vcpkg.
// cmake, ninja and sccache come from PATH.
import { execFileSync } from "node:child_process";
import { existsSync, readFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

export const REPOSITORY_ROOT = resolve(dirname(fileURLToPath(import.meta.url)), "..", "..");
export const ENGINE_DIR = join(REPOSITORY_ROOT, "engine");

export function readPins() {
  return JSON.parse(readFileSync(join(ENGINE_DIR, "toolchain.json"), "utf8"));
}

/** The command's stdout, or null when it cannot run or fails. */
function output(command, args, env = process.env) {
  try {
    return execFileSync(command, args, { encoding: "utf8", env, stdio: ["ignore", "pipe", "ignore"], windowsHide: true });
  } catch {
    return null;
  }
}

function firstVersion(text) {
  return /\d+\.\d+\.\d+/.exec(text ?? "")?.[0] ?? null;
}

export function locations(pins, env = process.env) {
  return {
    llvm: env.RETREAT_LLVM_ROOT || `C:/retreat-tools/llvm-${pins.llvm}`,
    emsdk: env.EMSDK || "C:/emsdk",
    vcpkg: env.VCPKG_ROOT || "C:/vcpkg",
  };
}

function visualStudioPath() {
  const vswhere = join(process.env["ProgramFiles(x86)"] ?? "", "Microsoft Visual Studio", "Installer", "vswhere.exe");
  const args = ["-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"];
  return output(vswhere, args)?.trim() || null;
}

/** Windows environment names are case-insensitive; one spelling each avoids both `Path` and `PATH`. */
function upperCaseEnvironment() {
  return Object.fromEntries(Object.entries(process.env).map(([name, value]) => [name.toUpperCase(), value]));
}

/** The environment after `vcvarsall.bat` for the pinned toolset and SDK, or null when it is not installed. */
function msvcEnvironment(pins) {
  const visualStudio = visualStudioPath();
  if (!visualStudio) return null;
  const vcvarsall = join(visualStudio, "VC", "Auxiliary", "Build", "vcvarsall.bat");
  if (!existsSync(vcvarsall)) return null;
  const command = `""${vcvarsall}" x64 ${pins.windows_sdk} -vcvars_ver=${pins.msvc_toolset} >nul && set"`;
  // vcvarsall itself calls vswhere by name, from the installer's folder.
  const installer = join(process.env["ProgramFiles(x86)"] ?? "", "Microsoft Visual Studio", "Installer");
  let text;
  try {
    text = execFileSync("cmd.exe", ["/d", "/s", "/c", command], {
      encoding: "utf8",
      windowsHide: true,
      windowsVerbatimArguments: true,
      env: { ...upperCaseEnvironment(), PATH: `${upperCaseEnvironment().PATH};${installer}` },
    });
  } catch {
    return null;
  }
  const env = {};
  for (const line of text.split(/\r?\n/)) {
    const equals = line.indexOf("=", 1);
    if (equals > 0) env[line.slice(0, equals).toUpperCase()] = line.slice(equals + 1);
  }
  const toolset = env.VCTOOLSVERSION?.startsWith(`${pins.msvc_toolset}.`);
  const sdk = env.WINDOWSSDKVERSION?.startsWith(pins.windows_sdk);
  return toolset && sdk ? env : null;
}

/** The environment cmake and ctest run in. Missing tools are reported by `toolchainProblems`, not here. */
export function buildEnvironment(pins) {
  const msvc = msvcEnvironment(pins);
  const found = locations(pins);
  const env = upperCaseEnvironment();
  Object.assign(env, msvc ?? {});
  env.RETREAT_LLVM_ROOT = found.llvm;
  env.EMSDK = found.emsdk;
  env.VCPKG_ROOT = found.vcpkg;
  // The vcpkg wasm triplet would otherwise take whatever emcc is first on PATH.
  env.EMSCRIPTEN_ROOT = `${found.emsdk}/upstream/emscripten`;
  return { env, msvcFound: msvc !== null };
}

/** What is installed here, in the shape `toolchainProblems` compares with the pins. */
export function probeToolchain(pins) {
  const found = locations(pins);
  const { env, msvcFound } = buildEnvironment(pins);
  const emscriptenVersion = join(found.emsdk, "upstream", "emscripten", "emscripten-version.txt");
  const vcpkgHasCommit = output("git", ["-C", found.vcpkg, "cat-file", "-e", `${pins.vcpkg_commit}^{commit}`]) !== null;
  return {
    locations: found,
    llvm: firstVersion(output(join(found.llvm, "bin", "clang-cl.exe"), ["--version"])),
    msvc: msvcFound,
    cmake: firstVersion(output("cmake", ["--version"], env)),
    ninja: firstVersion(output("ninja", ["--version"], env)),
    emsdk: existsSync(emscriptenVersion) ? firstVersion(readFileSync(emscriptenVersion, "utf8")) : null,
    vcpkg: existsSync(join(found.vcpkg, "vcpkg.exe")) && vcpkgHasCommit,
    sccache: firstVersion(output("sccache", ["--version"], env)),
    node_major: Number(process.versions.node.split(".")[0]),
  };
}

/** One line per tool that does not match its pin: what is wrong and what to do. Empty when all match. */
export function toolchainProblems(pins, found) {
  const problems = [];
  const check = (name, actual, wanted, fix) => {
    if (actual !== wanted) problems.push(`${name}: need ${wanted}, found ${actual ?? "nothing"}. ${fix}`);
  };
  check("LLVM", found.llvm, pins.llvm,
    `Unpack clang+llvm-${pins.llvm}-x86_64-pc-windows-msvc.tar.xz (github.com/llvm/llvm-project/releases) ` +
    `into C:/retreat-tools/llvm-${pins.llvm}, or set RETREAT_LLVM_ROOT.`);
  if (!found.msvc) {
    problems.push(`MSVC: need toolset ${pins.msvc_toolset} with Windows SDK ${pins.windows_sdk}. Add both in the ` +
      `Visual Studio Installer ("Individual components").`);
  }
  check("CMake", found.cmake, pins.cmake, `winget install Kitware.CMake --version ${pins.cmake}`);
  check("Ninja", found.ninja, pins.ninja, `winget install Ninja-build.Ninja --version ${pins.ninja}`);
  check("emsdk", found.emsdk, pins.emsdk,
    `In the emsdk folder (C:/emsdk or EMSDK): emsdk install ${pins.emsdk}, then emsdk activate ${pins.emsdk}.`);
  if (!found.vcpkg) {
    problems.push(`vcpkg: need a bootstrapped checkout containing commit ${pins.vcpkg_commit}. ` +
      `git clone https://github.com/microsoft/vcpkg C:/vcpkg (or git fetch there), then bootstrap-vcpkg.bat.`);
  }
  check("sccache", found.sccache, pins.sccache, `cargo install sccache --version ${pins.sccache} --locked`);
  check("Node", found.node_major, pins.node_major, `Install Node ${pins.node_major}.`);
  return problems;
}
