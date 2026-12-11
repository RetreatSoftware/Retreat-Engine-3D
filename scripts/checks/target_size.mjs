// Keeps a repository's `target/` under the size limit (root CLAUDE.md "Build size rules", decided with
// the user 2026-12-10). Cargo never deletes old compiled copies: every engine or module update and every
// incremental session leaves files behind, and folders reached 17-23 GB. Since every crate the
// repositories share comes from the PC's sccache (~/.cargo/config.toml), a cleaned folder builds again
// in about 1.5 min, so the runner cleans a folder over the limit before a check instead of a person
// remembering to.

import { lstatSync, readdirSync } from "node:fs";
import { join } from "node:path";
import { spawnSync } from "node:child_process";

/** The root CLAUDE.md limit for one repository's `target/`. */
export const TARGET_LIMIT_BYTES = 15 * 1024 ** 3;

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
