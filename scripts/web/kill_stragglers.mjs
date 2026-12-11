// Ends every process of one image whose command line names a text (here: a browser profile folder).
//
// Why (found 2026-12-11, migration task B): `taskkill /T` walks the process tree once, so a Chrome
// renderer that starts while it runs, or whose parent already exited, survives and keeps the profile
// locked (seen in the renderer spike; reproduced: 2 renderers left after 1 of 4 runs). Every Chrome
// process names its profile on its command line, and a profile belongs to one run, so this finds
// exactly the processes of that run. Windows only; elsewhere nothing happens.

import { spawnSync } from "node:child_process";

// A killed process stays listed while Windows tears it down, longer on a busy PC.
const DEADLINE_SECONDS = 15;

/**
 * Kills the processes named `imageName` whose command line holds `marker`, sweeping until none is
 * listed (at most `DEADLINE_SECONDS`). Returns how many it found. Synchronous, for `exit` handlers. Never throws.
 */
export function killProcessesNaming(marker, imageName) {
  if (process.platform !== "win32" || !marker) return 0;
  const quote = (text) => `'${text.replaceAll("'", "''")}'`;
  const script =
    `$seen = @{}; $until = (Get-Date).AddSeconds(${DEADLINE_SECONDS}); while ((Get-Date) -lt $until) {` +
    ` $found = @(Get-CimInstance Win32_Process -Filter ${quote(`Name='${imageName}'`)} |` +
    ` Where-Object { $_.CommandLine -and $_.CommandLine.Contains(${quote(marker)}) });` +
    ` if ($found.Count -eq 0) { break };` +
    ` foreach ($one in $found) { $seen[$one.ProcessId] = 1; Stop-Process -Id $one.ProcessId -Force -ErrorAction SilentlyContinue };` +
    ` Start-Sleep -Milliseconds 100 }; $seen.Count`;
  const result = spawnSync("powershell", ["-NoProfile", "-NonInteractive", "-Command", script], { encoding: "utf8", windowsHide: true, timeout: 60_000 });
  return Number.parseInt(result.stdout, 10) || 0;
}
