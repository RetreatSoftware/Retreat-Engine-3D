// Finds the submission that broke a batch (the check queue's bisection).
//
// A batch is an ordered list of `count` submissions merged onto `main` one after another. Prefix `k`
// is `main` plus the first `k` submissions. The runner already knows prefix `count` fails and `main`
// (prefix 0) is green. This finds the smallest `k` whose prefix fails: submission `k` (1-based) is the
// culprit, and prefix `k - 1` passed on the way, so those submissions can be pushed as they are.
//
// Assumes a failure stays once it appears (a later prefix contains the culprit). It costs about
// `log2(count)` full checks. `prefixFails(k)` runs the check on prefix `k` and returns whether it failed.

/** Smallest `k` in 1..count whose prefix fails, given that prefix `count` fails. */
export async function firstFailingPrefix(count, prefixFails) {
  if (!Number.isInteger(count) || count < 1) throw new Error(`firstFailingPrefix: count must be 1 or more, got ${count}`);
  let low = 1; // the answer is at least 1: prefix 0 is `main`, green
  let high = count; // prefix `count` is known to fail
  while (low < high) {
    const middle = Math.floor((low + high) / 2);
    if (await prefixFails(middle)) high = middle;
    else low = middle + 1;
  }
  return high;
}
