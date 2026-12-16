import assert from "node:assert/strict";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { brotliDecompressSync, gunzipSync } from "node:zlib";
import { compressWebFolder } from "./compress_web.mjs";
import { measureWebFolder } from "./web_sizes.mjs";

test("files that compress well get copies, and the sizes count the brotli one", () => {
  const folder = mkdtempSync(join(tmpdir(), "retreat-compress-"));
  const text = "retreat ".repeat(1000);
  writeFileSync(join(folder, "app.js"), text);
  writeFileSync(join(folder, "tiny.png"), "x");
  writeFileSync(join(folder, "retreat-server.json"), text);
  mkdirSync(join(folder, "scripts"));
  writeFileSync(join(folder, "scripts", "a.cmds"), text);
  compressWebFolder(folder, { gzip: true });
  assert.equal(brotliDecompressSync(readFileSync(join(folder, "app.js.br"))).toString(), text);
  assert.equal(gunzipSync(readFileSync(join(folder, "app.js.gz"))).toString(), text);
  for (const none of ["tiny.png.br", "retreat-server.json.br", "scripts/a.cmds.br"]) assert.ok(!existsSync(join(folder, none)), none);
  const sizes = measureWebFolder(folder);
  assert.ok(sizes.downloadBytes < sizes.uncompressedBytes);
  assert.equal(sizes.files, 3);
  rmSync(folder, { recursive: true, force: true });
});
