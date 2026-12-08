// node --test scripts/web/load_measure.test.mjs
import assert from "node:assert/strict";
import test from "node:test";

import { DownloadTally, downloadGroup, downloadKind, groupLine, measureLine } from "./load_measure.mjs";

test("files count by kind from their path", () => {
  assert.equal(downloadKind("http://127.0.0.1:5/game_bg.wasm"), "code");
  assert.equal(downloadKind("http://127.0.0.1:5/assets/models/city/a/house.glb"), "models");
  assert.equal(downloadKind("http://127.0.0.1:5/assets/models/city/prefabs/house.prefab.json"), "models");
  assert.equal(downloadKind("http://127.0.0.1:5/assets/models/city/palette/p.mip.png"), "images");
  assert.equal(downloadKind("http://127.0.0.1:5/assets/sounds/hit.wav"), "sounds");
  assert.equal(downloadKind("http://127.0.0.1:5/scripts/verify/a.cmds?x=1"), "other");
});

test("only finished downloads with a known url count", () => {
  const tally = new DownloadTally();
  tally.responseReceived("1", "http://x/a.glb");
  tally.responseReceived("2", "data:image/png;base64,AAAA");
  tally.loadingFinished("1", 1_500_000);
  tally.loadingFinished("2", 10);
  tally.loadingFinished("3", 99);
  assert.equal(tally.total(), 1_500_000);
  assert.equal(tally.requests, 1);
  assert.equal(
    measureLine(2, 12.34, tally, { gpu: 400e6, renderer: 900e6 }),
    "measure mark=2 t=12.3s downloaded_mb=1.5 requests=1 (code=0.0 models=1.5 images=0.0 sounds=0.0 other=0.0) gpu_process_mb=400 renderer_mb=900",
  );
  assert.match(measureLine(1, 0, tally, null), /gpu_process_mb=\? renderer_mb=\?$/);
});

test("files count in groups by folder", () => {
  assert.equal(downloadGroup("http://x/game_bg.wasm"), "code");
  assert.equal(downloadGroup("http://x/assets/models/city/a/house.glb"), "models/city");
  assert.equal(downloadGroup("http://x/assets/models/x.glb"), "models");
  assert.equal(downloadGroup("http://x/assets/sounds/hit.wav"), "sounds");
  assert.equal(downloadGroup("http://x/scripts/verify/a.cmds"), "other");
  const tally = new DownloadTally();
  tally.responseReceived("1", "http://x/assets/models/mines/a.glb");
  tally.responseReceived("2", "http://x/assets/models/city/b.glb");
  tally.responseReceived("3", "http://x/assets/models/city/c.glb");
  tally.loadingFinished("1", 2_000_000);
  tally.loadingFinished("2", 1_000_000);
  tally.loadingFinished("3", 500_000);
  assert.equal(groupLine(3, tally), "measure-groups mark=3 models/city=1.5 models/mines=2.0");
});
