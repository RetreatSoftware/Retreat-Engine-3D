import assert from "node:assert/strict";
import { mkdtempSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";

import { LOCAL_DEPS_MARKER, configText, gitSources, localDepsAreOn } from "./local_deps.mjs";

const LOCK = `version = 4

[[package]]
name = "bevy"
version = "0.20.1"
source = "registry+https://github.com/rust-lang/crates.io-index"

[[package]]
name = "retreat_engine_api"
version = "0.1.0"
source = "git+https://github.com/RetreatSoftware/Retreat-Engine-3D#2e13114abc"

[[package]]
name = "retreat_module_melee"
version = "0.1.0"
source = "git+https://github.com/RetreatSoftware/Retreat-Modules?branch=main#35e9f6d"

[[package]]
name = "other_git"
version = "0.1.0"
source = "git+https://github.com/someone/else#abc"

[[package]]
name = "dungeon_crawler"
version = "0.1.0"
`;

test("the Retreat git sources of a lock, by repository, without query or commit", () => {
  const sources = gitSources(LOCK);
  assert.deepEqual([...sources.keys()], ["https://github.com/RetreatSoftware/Retreat-Engine-3D", "https://github.com/RetreatSoftware/Retreat-Modules"]);
  assert.deepEqual([...sources.get("https://github.com/RetreatSoftware/Retreat-Modules")], ["retreat_module_melee"]);
});

test("the config patches each source with forward-slash paths and starts with the marker", () => {
  const text = configText([{ url: "https://github.com/RetreatSoftware/Retreat-Modules", crates: [{ name: "retreat_module_melee", path: "C:\\R\\Retreat-Modules\\crates\\retreat_module_melee" }] }]);
  assert.ok(text.startsWith(LOCAL_DEPS_MARKER));
  assert.match(text, /\[patch\."https:\/\/github\.com\/RetreatSoftware\/Retreat-Modules"\]\nretreat_module_melee = \{ path = "C:\/R\/Retreat-Modules\/crates\/retreat_module_melee" \}/);
  assert.doesNotMatch(text, /profile/, "local crates keep the game's own profile");
});

test("local dependencies count as on only when the config carries the marker", () => {
  const game = mkdtempSync(join(tmpdir(), "retreat-local-deps-"));
  try {
    assert.equal(localDepsAreOn(game), false);
    mkdirSync(join(game, ".cargo"));
    writeFileSync(join(game, ".cargo", "config.toml"), "[build]\njobs = 4\n");
    assert.equal(localDepsAreOn(game), false, "a config of someone else's is not ours");
    writeFileSync(join(game, ".cargo", "config.toml"), `${LOCAL_DEPS_MARKER}\n`);
    assert.equal(localDepsAreOn(game), true);
  } finally {
    rmSync(game, { recursive: true, force: true });
  }
});
