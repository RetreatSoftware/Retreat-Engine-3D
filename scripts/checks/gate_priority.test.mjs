import assert from "node:assert/strict";
import { test } from "node:test";

import { priorityFor } from "./gate_priority.mjs";

test("timing gates keep normal priority, every other gate runs below normal", () => {
  assert.equal(priorityFor("timing"), "normal");
  for (const pool of ["tool", "cargo", "native", "browser"]) assert.equal(priorityFor(pool), "below", pool);
});
