// The asset version of a web build: the name of the page's art cache (web/asset_cache.js) carries it, so a build with
// other art never answers from an older build's cache. One function for the Rust and the C++ web builds.
import { createHash } from "node:crypto";
import { existsSync, readFileSync, readdirSync } from "node:fs";
import { join, relative } from "node:path";

export function listFiles(directory) {
  return readdirSync(directory, { withFileTypes: true }).flatMap((entry) => {
    const path = join(directory, entry.name);
    return entry.isDirectory() ? listFiles(path) : [path];
  });
}

/** The first 16 hex digits of a SHA-256 over every file (path under `root`, then bytes) of the `folders` that exist. */
export function assetsVersion(root, folders) {
  const hash = createHash("sha256");
  for (const file of folders.filter((folder) => existsSync(folder)).flatMap(listFiles).sort()) {
    hash.update(relative(root, file).replaceAll("\\", "/"));
    hash.update("\0");
    hash.update(readFileSync(file));
  }
  return hash.digest("hex").slice(0, 16);
}
