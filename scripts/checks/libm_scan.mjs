#!/usr/bin/env node
// Fails when simulation code calls libm math. MSVC, glibc and Emscripten's libc differ in the last bits of
// sin, exp, pow and friends, so native and wasm would compute different worlds (root CLAUDE.md, "C++ rules";
// use retreat_coresdk_math: sine, cosine, arctangent2, ...). sqrt, fabs, floor and rounding are exact and allowed.
//
//   node scripts/checks/libm_scan.mjs <folder> [<folder> ...]      (paths relative to the working directory)
//
// The folders are the gate's `simulationFolders` (`cpp_gates.mjs`, gate `cpp_libm`): a new simulation
// library is added to its repository's list in `scripts/verify/all.mjs`. A folder is one library: every .cpp and
// .hpp below its `src/` and `include/` is read, nothing else (`tests/` and `bench/` are not simulation, and a test
// compares our math with `std::` on purpose). A missing folder, or one with neither, is an error: a renamed or
// rearranged library must not slip out silently.

import { existsSync, readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { resolve } from "node:path";

// Each name also with its f and l forms (sinf, powl).
const NAMES = [
  "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh",
  "exp", "exp2", "expm1", "log", "log2", "log10", "log1p", "pow", "cbrt", "hypot", "erf", "erfc", "tgamma",
  "lgamma", "fma", "fmin", "fmax", "fmod", "remainder", "sincos",
];
/** `lerp` and `midpoint` are flagged only when qualified: CoreSDK has its own exact `lerp` for vectors. */
const QUALIFIED_ONLY = ["lerp", "midpoint"];

/** The code of a C++ source with comments and string and character literals blanked (newlines kept). */
export function stripCommentsAndStrings(source) {
  const pattern = /\/\/[^\n]*|\/\*[\s\S]*?\*\/|R"([^(\s]*)\([\s\S]*?\)\1"|"(?:\\.|[^"\\\n])*"|(?<![0-9A-Za-z_])'(?:\\.|[^'\\\n])+'/g;
  return source.replace(pattern, (found) => found.replace(/[^\n]/g, " "));
}

/**
 * The libm calls (or `using std::` imports) in a source: `[{ line, call }]`. Member calls (`x.log(`) and
 * functions of another namespace (`foo::exp(`) are not libm.
 */
export function findLibmCalls(source) {
  const all = [...NAMES, ...QUALIFIED_ONLY].join("|");
  const pattern = new RegExp(`(?<![0-9A-Za-z_])((?:(?:::)?std::|::)?)(${all})[fl]?(?![0-9A-Za-z_])\\s*(\\(?)`, "g");
  const found = [];
  stripCommentsAndStrings(source)
    .split("\n")
    .forEach((text, index) => {
      for (const match of text.matchAll(pattern)) {
        const [whole, qualifier, name, after] = match;
        const before = text.slice(0, match.index);
        // A `std::` or `::` name is libm however it is used (`using std::sin;`, `&std::sin`, `(std::sin)(x)`).
        // An unqualified one only when called; any other use of the word is a variable.
        const unqualified = after !== "(" || /(\.|->|::)\s*$/.test(before) || QUALIFIED_ONLY.includes(name);
        if (qualifier === "" && unqualified) continue;
        found.push({ line: index + 1, call: whole.replace(/\s*\(?$/, "") });
      }
    });
  return found;
}

/** The parts of a library that are simulation code. */
const SCANNED_PARTS = ["src", "include"];

/** Every .cpp and .hpp below the scanned parts of `folder`, sorted. */
function sourceFiles(parts) {
  return parts
    .flatMap((part) => readdirSync(part, { recursive: true, withFileTypes: true }))
    .filter((entry) => entry.isFile() && /\.(cpp|hpp)$/.test(entry.name))
    .map((entry) => join(entry.parentPath, entry.name))
    .sort();
}

/** The report lines for `folders`; empty when clean. */
export function scanFolders(folders) {
  const problems = [];
  for (const folder of folders) {
    if (!existsSync(folder)) {
      problems.push(`${folder}: no such folder; fix the simulationFolders list in scripts/verify/all.mjs`);
      continue;
    }
    const parts = SCANNED_PARTS.map((part) => join(folder, part)).filter((part) => existsSync(part));
    if (parts.length === 0) {
      problems.push(`${folder}: has no src/ or include/; a simulationFolders entry is a library folder (scripts/verify/all.mjs)`);
      continue;
    }
    for (const file of sourceFiles(parts)) {
      for (const { line, call } of findLibmCalls(readFileSync(file, "utf8"))) {
        problems.push(`${file.replaceAll("\\", "/")}:${line}: ${call} is libm: use retreat_coresdk_math (results differ between targets)`);
      }
    }
  }
  return problems;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const folders = process.argv.slice(2);
  if (folders.length === 0) {
    console.error("usage: node scripts/checks/libm_scan.mjs <folder> [<folder> ...]");
    process.exit(2);
  }
  const problems = scanFolders(folders);
  for (const problem of problems) console.error(problem);
  if (problems.length === 0) console.log(`libm_scan: no libm calls in ${folders.join(", ")}`);
  process.exit(problems.length === 0 ? 0 : 1);
}
