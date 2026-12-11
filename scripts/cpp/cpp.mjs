#!/usr/bin/env node
// SHIM: the same file in every Retreat repository; only CPP_FOLDER differs. It never contains logic, so an
// old commit runs the tooling of its own CoreSDK pin and old runs stay reproducible. The tool is
// Retreat-CoreSDK/cpp/tools/cpp.mjs (usage there). Decided by task C1, 2026-12-11; engine CLAUDE.md "C++ toolchain".
//
// Which CoreSDK: `RETREAT_CORESDK_DIR` (a CoreSDK checkout; the development override, printed on every run and
// refused by the check queue), else the commit in `<CPP_FOLDER>/coresdk.pin`, fetched once per PC into
// `C:/retreat-tools/coresdk/<commit>` (RETREAT_CORESDK_CACHE overrides the folder). CoreSDK itself has no pin.
import { spawnSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, renameSync, rmSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const CPP_FOLDER = "engine";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..", "..");
const cppDir = join(root, CPP_FOLDER);
const pinFile = join(cppDir, "coresdk.pin");

function fail(message) {
  console.error(`cpp: ${message}`);
  process.exit(1);
}

function git(args, cwd) {
  const result = spawnSync("git", args, { cwd, encoding: "utf8", windowsHide: true });
  if (result.status !== 0) fail(`git ${args.join(" ")} failed: ${(result.stderr || result.error?.message || "").trim()}`);
  return result.stdout.trim();
}

/** `{ url, commit }` of coresdk.pin (lines `url <git url>` and `commit <sha>`). */
function readPin() {
  const text = readFileSync(pinFile, "utf8");
  const url = /^url\s+(\S+)/m.exec(text)?.[1];
  const commit = /^commit\s+([0-9a-f]{40})\s*$/m.exec(text)?.[1];
  if (!url || !commit) fail(`${pinFile} needs the lines "url <git url>" and "commit <40 hex characters>"`);
  return { url, commit };
}

/** The `cpp/` folder of the CoreSDK checkout to use. */
function coresdkCpp() {
  if (!existsSync(pinFile)) return cppDir; // this is CoreSDK
  const override = process.env.RETREAT_CORESDK_DIR;
  if (override) {
    console.log(`cpp: using the CoreSDK checkout ${override} (RETREAT_CORESDK_DIR) instead of the pin; the check queue refuses this`);
    return join(override, "cpp");
  }
  const { url, commit } = readPin();
  const cache = process.env.RETREAT_CORESDK_CACHE || "C:/retreat-tools/coresdk";
  const target = join(cache, commit.slice(0, 12));
  if (existsSync(join(target, "cpp", "tools", "cpp.mjs"))) return join(target, "cpp");
  // Fetched into a folder of our own and renamed, so two sessions fetching at once never share a half-made checkout.
  const temporary = join(cache, `.fetch-${process.pid}`);
  console.log(`cpp: fetching CoreSDK ${commit.slice(0, 12)} from ${url}`);
  rmSync(temporary, { recursive: true, force: true });
  mkdirSync(temporary, { recursive: true });
  git(["init", "--quiet"], temporary);
  git(["fetch", "--quiet", "--depth", "1", url, commit], temporary);
  git(["checkout", "--quiet", "FETCH_HEAD"], temporary);
  try {
    renameSync(temporary, target);
  } catch (error) {
    rmSync(temporary, { recursive: true, force: true });
    if (!existsSync(join(target, "cpp", "tools", "cpp.mjs"))) fail(`cannot place the CoreSDK checkout in ${target}: ${error.message}`);
  }
  return join(target, "cpp");
}

const coresdk = coresdkCpp();
const { main } = await import(pathToFileURL(join(coresdk, "tools", "cpp.mjs")).href);
process.exit(await main({ root, cppDir, coresdkCpp: coresdk, argv: process.argv.slice(2) }));
