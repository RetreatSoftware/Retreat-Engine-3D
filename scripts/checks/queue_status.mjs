// Shows the check queue: `node scripts/checks/queue_status.mjs [<submission id>]`.
// With an id: that submission's result (exit 0 pass, 1 fail, 2 not final yet). Without: every pending
// submission and whether a runner is alive.

import { pathToFileURL } from "node:url";

import { isFinal, listPending, liveRunnerPid, queueFolder, readResult } from "./check_queue.mjs";

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const folder = queueFolder();
  const id = process.argv[2];
  if (id) {
    const result = readResult(id, folder);
    console.log(result ? JSON.stringify(result, null, 2) : `no submission ${id} in ${folder}`);
    process.exit(!result ? 1 : !isFinal(result) ? 2 : result.status === "pass" ? 0 : 1);
  }
  const runner = liveRunnerPid(folder);
  console.log(`queue folder: ${folder}`);
  console.log(runner ? `runner: process ${runner}` : "runner: none (queue_submit.mjs starts one)");
  const pending = listPending(folder);
  console.log(`${pending.length} pending`);
  for (const entry of pending) console.log(`  ${entry.id} ${readResult(entry.id, folder)?.status ?? "?"} ${entry.label}`);
}
