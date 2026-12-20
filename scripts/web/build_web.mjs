#!/usr/bin/env node
// The one web build of every Retreat game: `node <engine checkout>/scripts/web/build_web.mjs --cpp <web-dev|web-release> ...`.
// The work is `build_web_cpp.mjs` (it lists the options and what it writes). `--cpp` stays in the command line so
// every repository's existing scripts keep working; a call without it fails with that explanation.

if (!process.argv.includes("--cpp")) {
  console.error("build_web.mjs: only the C++ build exists now; run `node scripts/web/build_web.mjs --cpp <web-dev|web-release> [options]` (see scripts/web/build_web_cpp.mjs)");
  process.exit(2);
}
const { buildWebCpp } = await import("./build_web_cpp.mjs");
buildWebCpp(process.argv.slice(2));
