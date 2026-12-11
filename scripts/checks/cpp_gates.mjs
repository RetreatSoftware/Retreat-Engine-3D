// The C++ gates of a check list, one definition for every repository (`scripts/verify/all.mjs` and the
// template `scripts/checks/template/all.mjs`). The repository's own `scripts/cpp/cpp.mjs` does the work.
// Why each is shaped so: engine CLAUDE.md, "One check runner".

import { availableParallelism } from "node:os";

/** Ninja jobs of one C++ gate: half the threads, because Cargo gates run beside it. */
export function cppBuildJobs(threads = availableParallelism()) {
  return Math.max(2, Math.floor(threads / 2));
}

/**
 * The gates. `verify` lists the C++ verify script stems (`scripts/verify/<stem>.cmds`) run with `app`
 * (the built executable) once a repository has one; empty until then.
 * Risk: format, tidy, native tests and web build/tests run from "low" (pools `tool` and `cpp`), ASan from
 * "medium", the verify scripts from "medium" (pool `native`).
 */
export function cppGates({ script = "scripts/cpp/cpp.mjs", verify = [], app = null, appEnv = {} } = {}) {
  const env = { CMAKE_BUILD_PARALLEL_LEVEL: String(cppBuildJobs()) };
  // One resource per `vcpkg_installed` folder (native, web): two configures must not write into one.
  const gate = (name, uses, args, extra = {}) => ({ name, pool: "cpp", uses: [uses], env, run: ["node", script, ...args], ...extra });
  if (verify.length > 0 && !app) throw new Error("cppGates: verify scripts need the app that runs them");
  return [
    { name: "cpp_format", pool: "tool", mode: "both", run: ["node", script, "format-check"] },
    gate("cpp_native", "cpp-native", ["test", "native-debug"]),
    gate("cpp_tidy", "cpp-native", ["tidy"]),
    gate("cpp_web", "cpp-web", ["test", "web-dev"]),
    gate("cpp_asan", "cpp-native", ["test", "native-asan"], { minRisk: "medium" }),
    // `--fast`: only the tests the change can reach (`changed_tests.mjs`); nothing when no C++ changed.
    gate("cpp_changed", "cpp-native", ["test-changed"], { mode: "fast" }),
    ...verify.map((stem) => ({
      name: `cpp_verify:${stem}`,
      pool: "native",
      needs: ["cpp_native"],
      env: appEnv,
      run: [app, "--headless", "--commands", `scripts/verify/${stem}.cmds`],
    })),
  ];
}
