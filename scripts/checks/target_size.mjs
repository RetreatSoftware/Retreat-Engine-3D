// Keeps a repository's `target/` under the size limit (root CLAUDE.md "Build size rules", decided with
// the user 2026-12-10). Cargo never deletes old compiled copies: every engine or module update and every
// incremental session leaves files behind, and folders reached 17-23 GB. Since every crate the
// repositories share comes from the PC's sccache (~/.cargo/config.toml), a cleaned folder builds again
// in about 1.5 min, so the runner cleans a folder over the limit before a check instead of a person
// remembering to.
//
// The C++ build folders (`engine/build/`, and the same in the other repositories) are kept the same way,
// with their own limit. Measured 2026-12-11 in the engine after all five presets: 4.6 GB, 3.7 GB of it
// `vcpkg_installed` (the built dependencies). Over the limit the preset folders go first (sccache
// brings the objects back); `vcpkg_installed` goes only if that is not enough, because restoring it
// holds the PC's one vcpkg lock.

import { existsSync, lstatSync, readdirSync, rmSync } from "node:fs";
import { join } from "node:path";
import { spawnSync } from "node:child_process";

/** The root CLAUDE.md limit for one repository's `target/`. */
export const TARGET_LIMIT_BYTES = 15 * 1024 ** 3;

/** The root CLAUDE.md limit for one C++ build folder. */
export const CPP_BUILD_LIMIT_BYTES = 10 * 1024 ** 3;
/** Where a repository's C++ builds go (`<source folder>/build`; the layout of the migration plan). */
export const CPP_BUILD_FOLDERS = ["engine/build", "cpp/build", "modules/build", "forge/build", "game/build"];
const DEPENDENCY_FOLDER = "vcpkg_installed";

/** Bytes of every file below `dir` (0 when it does not exist; unreadable entries are skipped). */
export function folderBytes(dir) {
  let total = 0;
  let entries;
  try {
    entries = readdirSync(dir, { withFileTypes: true });
  } catch {
    return 0;
  }
  for (const entry of entries) {
    const path = join(dir, entry.name);
    if (entry.isDirectory()) total += folderBytes(path);
    else {
      try {
        total += lstatSync(path).size;
      } catch {
        // A file removed while we walk: it no longer counts.
      }
    }
  }
  return total;
}

/** Whether a `target/` of `bytes` must be cleaned (pure). */
export function mustClean(bytes, limit = TARGET_LIMIT_BYTES) {
  return bytes > limit;
}

const gigabytes = (bytes) => `${(bytes / 1024 ** 3).toFixed(1)} GB`;

/** Measures `<root>/target` and runs `cargo clean` there when it is over the limit. A failed clean
 * (a file another process holds) is reported and the check goes on. */
export function pruneTarget(root, print, limit = TARGET_LIMIT_BYTES) {
  // No Cargo.toml: a C++ repository. Its `target/` holds only check logs and pictures, and `cargo clean` has nothing to do.
  if (!existsSync(join(root, "Cargo.toml"))) return { bytes: 0, cleaned: false };
  const bytes = folderBytes(join(root, "target"));
  if (!mustClean(bytes, limit)) return { bytes, cleaned: false };
  print(`target/ is ${gigabytes(bytes)}, over the ${gigabytes(limit)} limit: cargo clean (the build comes back from sccache)`);
  const result = spawnSync("cargo", ["clean"], { cwd: root, encoding: "utf8", windowsHide: true });
  if (result.status !== 0) {
    print(`cargo clean failed (${(result.stderr || "").trim().split("\n").pop()}); going on with the folder as it is`);
    return { bytes, cleaned: false };
  }
  return { bytes, cleaned: true };
}

/** Removes a preset folder, its CMake state first: a half-deleted folder is then configured from scratch. */
function removePreset(folder) {
  for (const file of ["build.ninja", "CMakeCache.txt", "retreat_toolchain.json"]) rmSync(join(folder, file), { force: true });
  rmSync(folder, { recursive: true, force: true });
}

/**
 * Measures each C++ build folder of `root` and cleans one over the limit. A folder a running program
 * holds is reported and left; the check goes on.
 */
export function pruneCppBuilds(root, print, limit = CPP_BUILD_LIMIT_BYTES) {
  for (const relative of CPP_BUILD_FOLDERS) {
    const build = join(root, relative);
    const bytes = folderBytes(build);
    if (!mustClean(bytes, limit)) continue;
    print(`${relative}/ is ${gigabytes(bytes)}, over the ${gigabytes(limit)} limit: removing the preset folders`);
    try {
      for (const entry of readdirSync(build, { withFileTypes: true })) {
        if (entry.isDirectory() && entry.name !== DEPENDENCY_FOLDER) removePreset(join(build, entry.name));
      }
      if (mustClean(folderBytes(build), limit)) rmSync(build, { recursive: true, force: true });
    } catch (error) {
      print(`could not clean ${relative}/ (${error.message}); going on with the folder as it is`);
    }
  }
}
