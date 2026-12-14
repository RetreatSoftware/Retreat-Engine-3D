// The C++ gates of a check list, one definition for every repository (`scripts/verify/all.mjs` and the
// template `scripts/checks/template/all.mjs`). The repository's own `scripts/cpp/cpp.mjs` does the work.
// Why each is shaped so: engine CLAUDE.md, "One check runner".

import { availableParallelism } from "node:os";
import { fileURLToPath } from "node:url";

/** Ninja jobs of one C++ gate: half the threads, because Cargo gates run beside it. */
export function cppBuildJobs(threads = availableParallelism()) {
  return Math.max(2, Math.floor(threads / 2));
}

/**
 * The gates. `verify` lists the C++ verify script stems (`scripts/verify/<stem>.cmds`) run with `app`
 * (the built executable) once a repository has one; empty until then.
 * Risk: format, tidy, native tests and web build/tests run from "low" (pools `tool` and `cpp`), ASan and the
 * release tests (`cpp_release_native`, `cpp_release_web`) from "medium", the verify scripts from "medium" (pool
 * `native`). The release tests also run at "low" when a changed file matches `simulationMath`: the repository's
 * simulation-math paths (patterns as in `whenChanged`), where an optimizer or a wasm release difference can
 * change the bits (decided by task C1, replacing D1's interim rule that a session runs release builds itself).
 * `simulationFolders` are the folders of simulation code: the gate `cpp_libm` (from "low", also in `--fast`)
 * fails when one calls libm math (`libm_scan.mjs`).
 */
export function cppGates({ script = "scripts/cpp/cpp.mjs", verify = [], app = null, appEnv = {}, simulationMath = [], simulationFolders = [], verifyUses = {} } = {}) {
  const env = { CMAKE_BUILD_PARALLEL_LEVEL: String(cppBuildJobs()) };
  // One resource per `vcpkg_installed` folder (native, web): two configures must not write into one.
  const gate = (name, uses, args, extra = {}) => ({ name, pool: "cpp", uses: [uses], env, run: ["node", script, ...args], ...extra });
  const lowWhenChanged = simulationMath.length > 0 ? { lowWhenChanged: { paths: simulationMath } } : {};
  const releaseGates = [
    gate("cpp_release_native", "cpp-native", ["test", "native-release"], { minRisk: "medium", ...lowWhenChanged }),
    gate("cpp_release_web", "cpp-web", ["test", "web-release"], { minRisk: "medium", ...lowWhenChanged }),
  ];
  if (verify.length > 0 && !app) throw new Error("cppGates: verify scripts need the app that runs them");
  const libm = fileURLToPath(new URL("./libm_scan.mjs", import.meta.url));
  const libmGates = simulationFolders.length > 0 ? [{ name: "cpp_libm", pool: "tool", mode: "both", run: ["node", libm, ...simulationFolders] }] : [];
  return [
    ...libmGates,
    { name: "cpp_format", pool: "tool", mode: "both", run: ["node", script, "format-check"] },
    gate("cpp_native", "cpp-native", ["test", "native-debug"]),
    // Tidy reads the compile database but does not regenerate it: the build before it does. Without that, a commit
    // that adds a library fails in a warm clone (the queue's) with "file not found".
    gate("cpp_tidy", "cpp-native", ["tidy"], { needs: ["cpp_native"] }),
    gate("cpp_web", "cpp-web", ["test", "web-dev"]),
    gate("cpp_asan", "cpp-native", ["test", "native-asan"], { minRisk: "medium" }),
    // `--fast`: only the tests the change can reach (`changed_tests.mjs`); nothing when no C++ changed.
    gate("cpp_changed", "cpp-native", ["test-changed"], { mode: "fast" }),
    ...releaseGates,
    ...verify.map((stem) => ({
      name: `cpp_verify:${stem}`,
      pool: "native",
      needs: ["cpp_native"],
      uses: verifyUses[stem] ?? [],
      env: appEnv,
      run: [app, "--headless", "--commands", `scripts/verify/${stem}.cmds`],
    })),
  ];
}
