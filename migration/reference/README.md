# Reference output of the frozen Rust engine (migration task G)

Rust commit `a65adb6`. Captured 2026-12-11 on Windows 11, Ryzen 5 7600, AMD Radeon RX 7600 (driver 26.11.2),
Vulkan.

| Folder | Proves | Produced by | Used by |
|---|---|---|---|
| `values/` | exact JSON, errors, paths, layout, quantization | throwaway dump program (see `values/README.md`) | C++ engine tasks, exact match |
| `scripts/` | every `.cmds` script: log, asserted values and hashes, snapshots | `retreat_sandbox --headless [--no-render] --commands <script>`, `BEVY_ASSET_ROOT=sandbox` | C++ script runner and renderer tasks, S gate |
| `multiprocess/` | server plus client network scenarios | `scripts/verify/network/run.mjs --scenario <name>` | C++ network tasks |

`scripts/results.json` lists each script's exit code, seconds and images.

- **Images are JPEG quality 90 converted from the PNGs** (full 1280x720), for side-by-side review only; C++
  pictures will not match pixel for pixel. Hashes and asserted values in the logs are exact.
- `state.hash` values come from Rapier physics: C++ re-records them (plan section 5).
- Failed on the frozen build when run alone: `verify/browser/text_field_page.cmds` (browser only, needs a typist)
  and `verify/hot_reload/texture.cmds` (needs its driver; `scripts/verify/hot_reload_texture.sh` passes, in
  `scripts/verify/hot_reload/`).
- Not captured: `scripts/verify/windowed/` (needs a window), browser runs, network `--browser`.

Also: `commands.txt` (every command id the sandbox registers, from the unknown-command error; usage strings and
client permission are in the frozen source) and `saves/` (real save files: a script with
`save.use_platform_backend`; `score.add`/`score.save`, `save.write`).
