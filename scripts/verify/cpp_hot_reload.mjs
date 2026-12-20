// Hot reload check of the C++ sandbox (native; port of hot_reload_texture.sh): a texture file that changes on disk
// while the app runs must show up in the picture. The app gets its own copy of the assets (RETREAT_ASSET_ROOT), so
// no file of the repository changes. Usage: node scripts/verify/cpp_hot_reload.mjs <sandbox executable>
import { spawn } from "node:child_process";
import { cpSync, existsSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..", "..");
const app = process.argv[2];
const assetRoot = join(root, "target", "hot_reload_assets");
const probe = join(assetRoot, "assets", "textures", "hot_reload_probe.png");
const snapshot = (name) => join(root, "target", "snapshots", "cpp", `${name}.png`);

function fail(message) {
  console.error(`cpp_hot_reload: ${message}`);
  process.exit(1);
}

if (!app) fail("usage: node scripts/verify/cpp_hot_reload.mjs <sandbox executable>");
rmSync(assetRoot, { recursive: true, force: true });
cpSync(join(root, "sandbox", "assets"), join(assetRoot, "assets"), { recursive: true });
// Written, not copied: a copy keeps the source's modification time, which is what the reload watches.
writeFileSync(probe, readFileSync(join(assetRoot, "assets", "textures", "checker.png")));
rmSync(snapshot("hot_reload_before"), { force: true });
rmSync(snapshot("hot_reload_after"), { force: true });

const child = spawn(app, ["--headless", "--commands", "scripts/verify/cpp_hot_reload/texture.cmds"], {
  cwd: root,
  env: { ...process.env, RETREAT_ASSET_ROOT: assetRoot },
  stdio: "inherit",
  windowsHide: true,
});
const swap = setInterval(() => {
  if (existsSync(snapshot("hot_reload_before"))) {
    clearInterval(swap);
    writeFileSync(probe, readFileSync(join(root, "scripts", "verify", "cpp_hot_reload", "probe_red.png")));
  }
}, 100);
const timeout = setTimeout(() => {
  child.kill();
  fail("no result after 120 s");
}, 120_000);

child.on("exit", (code) => {
  clearInterval(swap);
  clearTimeout(timeout);
  if (code !== 0) fail(`the sandbox exited with ${code}`);
  if (readFileSync(snapshot("hot_reload_before")).equals(readFileSync(snapshot("hot_reload_after")))) {
    fail("the picture did not change: the reloaded texture was not drawn");
  }
  console.log("cpp_hot_reload: the texture reloaded and the picture changed");
});
