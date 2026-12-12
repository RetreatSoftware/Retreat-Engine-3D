// Runs a command and requires it to FAIL with a given message: the proof that a failing script fails a run
// (migration task E3). Used by the gate `cpp_verify_fails:<stem>` in all.mjs.
//
//   node scripts/verify/expect_failure.mjs "<expected text in the output>" <program> <args...>
//
// Passes (exit 0) only when the program exits with code 1 and its output holds the text; anything else fails with
// what happened.
import { spawnSync } from "node:child_process";

const [expected, program, ...args] = process.argv.slice(2);
if (!expected || !program) {
  console.error('usage: node expect_failure.mjs "<expected text>" <program> <args...>');
  process.exit(2);
}
const result = spawnSync(program, args, { encoding: "utf8", windowsHide: true, timeout: 600000 });
const output = `${result.stdout ?? ""}${result.stderr ?? ""}`;
if (result.error) {
  console.error(`expect_failure: could not run ${program}: ${result.error.message}`);
  process.exit(1);
}
if (result.status !== 1) {
  console.error(`expect_failure: ${program} exited with ${result.status}, expected 1 (a failing script). Output:\n${output}`);
  process.exit(1);
}
if (!output.includes(expected)) {
  console.error(`expect_failure: exit code 1 as expected, but the output does not hold ${JSON.stringify(expected)}. Output:\n${output}`);
  process.exit(1);
}
console.log(`expect_failure: ${program} failed with exit code 1 and the expected message`);
