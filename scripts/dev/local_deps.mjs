// Builds a game against the Retreat repositories checked out beside it instead of the commits its
// Cargo.lock pins (decided with the user 2026-12-10: an engine or module change reached a game only after
// a push and `cargo update`).
//
//   node ../Retreat-Engine-3D/scripts/dev/local_deps.mjs on       (run in the game's folder)
//   node ../Retreat-Engine-3D/scripts/dev/local_deps.mjs off
//   node ../Retreat-Engine-3D/scripts/dev/local_deps.mjs status
//
// `on` writes the game's `.cargo/config.toml` (gitignored; it starts with LOCAL_DEPS_MARKER): a `[patch]`
// per Retreat git source in Cargo.lock whose repository folder exists beside the game, pointing each crate
// the game uses at its local folder. Path dependencies get the dev profile's incremental cache, so a module
// edit rebuilds in about 9 s (measured in Dungeon-Crawler 2026-12-10). Their opt-level stays 3 (the
// `"*"` override): opt-level 1 rebuilt the same edit in the same 9 s and would only slow the game.
// Cargo then rewrites Cargo.lock for the local paths, so `on` saves the lock first
// (`target/local_deps/Cargo.lock`) and `off` puts it back and deletes the config.
// `queue_submit.mjs` refuses a repository with local dependencies on: the check queue tests a plain clone,
// which has only the pinned commits.
//
// Pure parts (`gitSources`, `configText`) are tested in `local_deps.test.mjs`.

import { execFileSync } from "node:child_process";
import { copyFileSync, existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { basename, dirname, join, resolve } from "node:path";
import { pathToFileURL } from "node:url";

/** The first line of a config this script wrote; never overwrite a config without it. */
export const LOCAL_DEPS_MARKER = "# retreat-local-deps: written by Retreat-Engine-3D/scripts/dev/local_deps.mjs; `local_deps.mjs off` removes it";
const RETREAT_GIT_PREFIX = "https://github.com/RetreatSoftware/";

/** Whether `game` has local dependencies on (its config was written by this script). */
export function localDepsAreOn(game) {
  const config = join(game, ".cargo", "config.toml");
  return existsSync(config) && readFileSync(config, "utf8").startsWith(LOCAL_DEPS_MARKER);
}

/**
 * The Retreat git sources of a Cargo.lock: `Map<url, Set<crate name>>`, the url without `?` or `#`.
 * Pure.
 */
export function gitSources(lockText) {
  const sources = new Map();
  for (const block of lockText.split(/\r?\n\[\[package\]\]/)) {
    const name = /^name = "([^"]+)"/m.exec(block)?.[1];
    const source = /^source = "git\+([^"?#]+)/m.exec(block)?.[1];
    if (!name || !source || !source.startsWith(RETREAT_GIT_PREFIX)) continue;
    if (!sources.has(source)) sources.set(source, new Set());
    sources.get(source).add(name);
  }
  return sources;
}

/**
 * The config text: `patches` is `[{ url, crates: [{ name, path }] }]`. Paths use forward slashes (TOML
 * strings would read backslashes as escapes). Pure.
 */
export function configText(patches) {
  const lines = [LOCAL_DEPS_MARKER, ""];
  for (const { url, crates } of patches) {
    lines.push(`[patch."${url}"]`);
    for (const { name, path } of crates) lines.push(`${name} = { path = "${path.replaceAll("\\", "/")}" }`);
    lines.push("");
  }
  return lines.join("\n");
}

/** The crate folders of a local repository: `Map<name, folder>` (cargo metadata, no dependencies). */
function localCrates(repository) {
  const json = execFileSync("cargo", ["metadata", "--no-deps", "--format-version", "1"], { cwd: repository, encoding: "utf8", maxBuffer: 64 * 1024 * 1024, windowsHide: true });
  return new Map(JSON.parse(json).packages.map((pack) => [pack.name, dirname(pack.manifest_path)]));
}

/**
 * The patches for `game`: every Retreat source of its pinned lock whose folder exists beside it. When local
 * dependencies are already on, Cargo has rewritten Cargo.lock for the paths, so the saved lock is read.
 */
function patchesFor(game) {
  const patches = [];
  const skipped = [];
  const pinnedLock = localDepsAreOn(game) && existsSync(lockBackup(game)) ? lockBackup(game) : join(game, "Cargo.lock");
  for (const [url, names] of gitSources(readFileSync(pinnedLock, "utf8"))) {
    const repository = resolve(game, "..", basename(url));
    if (!existsSync(join(repository, "Cargo.toml"))) {
      skipped.push(`${url} (no checkout at ${repository})`);
      continue;
    }
    const folders = localCrates(repository);
    const missing = [...names].filter((name) => !folders.has(name));
    if (missing.length > 0) throw new Error(`local_deps: ${repository} has no crate ${missing.join(", ")} that ${join(game, "Cargo.lock")} uses; update that checkout (git pull) and try again`);
    patches.push({ url, crates: [...names].sort().map((name) => ({ name, path: folders.get(name) })) });
  }
  return { patches, skipped };
}

function lockBackup(game) {
  return join(game, "target", "local_deps", "Cargo.lock");
}

export function turnOn(game, print = console.log) {
  const config = join(game, ".cargo", "config.toml");
  if (existsSync(config) && !localDepsAreOn(game)) throw new Error(`local_deps: ${config} exists and was not written by this script; move it away first`);
  const { patches, skipped } = patchesFor(game);
  if (patches.length === 0) throw new Error(`local_deps: no Retreat repository from ${join(game, "Cargo.lock")} is checked out beside ${game}`);
  if (!localDepsAreOn(game)) {
    mkdirSync(dirname(lockBackup(game)), { recursive: true });
    copyFileSync(join(game, "Cargo.lock"), lockBackup(game));
  }
  mkdirSync(dirname(config), { recursive: true });
  writeFileSync(config, configText(patches));
  for (const { url, crates } of patches) print(`local_deps: ${crates.length} crate(s) of ${url} from ${resolve(game, "..", basename(url))}`);
  for (const line of skipped) print(`local_deps: kept pinned: ${line}`);
  print("local_deps: on. Run `local_deps.mjs off` before committing (queue_submit refuses while it is on).");
}

export function turnOff(game, print = console.log) {
  if (!localDepsAreOn(game)) {
    print("local_deps: already off");
    return;
  }
  rmSync(join(game, ".cargo", "config.toml"));
  if (readdirSync(join(game, ".cargo")).length === 0) rmSync(join(game, ".cargo"), { recursive: true });
  if (existsSync(lockBackup(game))) {
    copyFileSync(lockBackup(game), join(game, "Cargo.lock"));
    rmSync(lockBackup(game));
  }
  print("local_deps: off; Cargo.lock is back to the pinned commits");
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const game = process.cwd();
  const action = process.argv[2];
  try {
    if (!existsSync(join(game, "Cargo.lock"))) throw new Error(`local_deps: run it in a game's folder (no Cargo.lock in ${game})`);
    if (action === "on") turnOn(game);
    else if (action === "off") turnOff(game);
    else if (action === "status") console.log(`local_deps: ${localDepsAreOn(game) ? "on" : "off"}`);
    else throw new Error("usage: node ../Retreat-Engine-3D/scripts/dev/local_deps.mjs on|off|status (in the game's folder)");
  } catch (error) {
    console.error(error.message);
    process.exit(1);
  }
}
