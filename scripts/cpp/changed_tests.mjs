// Which C++ unit tests a change can reach (`cpp.mjs test-changed`, the `--fast` check). Pure apart
// from reading CMake's File API reply, so `changed_tests.test.mjs` checks the rule.
//
// A changed file belongs to the targets of the nearest folder above it that declares targets; its tests
// are the test executables of those targets and of every target that links them. A C++ file outside
// every such folder (the root CMakeLists, cmake/, vcpkg.json, the presets, these scripts) runs all.

import { existsSync, readFileSync, readdirSync } from "node:fs";
import { join } from "node:path";

const TEST_SUFFIX = "_test";

/** The changed repository paths that can change what C++ builds or does. */
export function cppChanges(changed) {
  return changed.filter((path) => (path.startsWith("engine/") || path.startsWith("scripts/cpp/")) && !path.endsWith(".md"));
}

/**
 * `targets`: `{ id, name, dir, dependencies: [id] }`, `dir` relative to `engine/` ("." for its root).
 * Returns `{ all: true }` or `{ all: false, tests: [names] }`.
 */
export function selectTests(changed, targets) {
  const seeds = new Set();
  for (const path of cppChanges(changed)) {
    if (!path.startsWith("engine/")) return { all: true };
    const inEngine = path.slice("engine/".length);
    const above = targets.filter((target) => target.dir !== "." && inEngine.startsWith(`${target.dir}/`));
    if (above.length === 0) return { all: true };
    const nearest = Math.max(...above.map((target) => target.dir.length));
    above.filter((target) => target.dir.length === nearest).forEach((target) => seeds.add(target.id));
  }
  // Everything that links a seed, however indirectly.
  for (let grew = true; grew; ) {
    grew = false;
    for (const target of targets) {
      if (!seeds.has(target.id) && target.dependencies.some((id) => seeds.has(id))) {
        seeds.add(target.id);
        grew = true;
      }
    }
  }
  const tests = targets.filter((target) => seeds.has(target.id) && target.name.endsWith(TEST_SUFFIX));
  return { all: false, tests: tests.map((target) => target.name).sort() };
}

/** The file that asks CMake to write the target graph at its next configure. */
export function requestTargetGraph(buildDir) {
  return join(buildDir, ".cmake", "api", "v1", "query", "codemodel-v2");
}

/** The targets of a configured build folder, or `null` when CMake wrote no reply there. */
export function readTargets(buildDir) {
  const replyDir = join(buildDir, ".cmake", "api", "v1", "reply");
  if (!existsSync(replyDir)) return null;
  const read = (file) => JSON.parse(readFileSync(join(replyDir, file), "utf8"));
  const index = readdirSync(replyDir).filter((file) => file.startsWith("index-")).sort().at(-1);
  const codemodel = index && read(index).objects.find((object) => object.kind === "codemodel");
  if (!codemodel) return null;
  return read(codemodel.jsonFile).configurations[0].targets.map(({ jsonFile }) => {
    const target = read(jsonFile);
    return { id: target.id, name: target.name, dir: target.paths.source, dependencies: (target.dependencies ?? []).map((dependency) => dependency.id) };
  });
}
