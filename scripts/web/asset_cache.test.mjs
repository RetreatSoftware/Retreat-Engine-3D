// node --test scripts/web/asset_cache.test.mjs
import assert from "node:assert/strict";
import test from "node:test";

import { ASSET_CACHE_PREFIX, installAssetCache, isCachedAsset, staleAssetCaches } from "../../web/asset_cache.js";

const ORIGIN = "https://192.168.0.5:8443";

test("only same-origin GETs under /assets/ are kept", () => {
  assert.equal(isCachedAsset("/assets/models/city/a.glb", "GET", ORIGIN), true);
  assert.equal(isCachedAsset(`${ORIGIN}/assets/sounds/hit.wav`, undefined, ORIGIN), true);
  assert.equal(isCachedAsset("/game_bg.wasm", "GET", ORIGIN), false);
  assert.equal(isCachedAsset("/retreat-server.json", "GET", ORIGIN), false);
  assert.equal(isCachedAsset("/scripts/verify/a.cmds", "GET", ORIGIN), false);
  assert.equal(isCachedAsset("https://other.example/assets/a.glb", "GET", ORIGIN), false);
  assert.equal(isCachedAsset("/assets/a.glb", "POST", ORIGIN), false);
});

test("caches of other builds are the stale ones", () => {
  const names = [`${ASSET_CACHE_PREFIX}old`, `${ASSET_CACHE_PREFIX}new`, "someone-else"];
  assert.deepEqual(staleAssetCaches(names, `${ASSET_CACHE_PREFIX}new`), [`${ASSET_CACHE_PREFIX}old`]);
});

/** A fake Cache Storage holding plain objects as responses. */
function fakeCaches(names = []) {
  const stores = new Map(names.map((name) => [name, new Map()]));
  return {
    stores,
    open: async (name) => {
      if (!stores.has(name)) stores.set(name, new Map());
      const store = stores.get(name);
      return {
        match: async (key) => store.get(key),
        put: async (key, response) => void store.set(key, response),
      };
    },
    keys: async () => [...stores.keys()],
    delete: async (name) => stores.delete(name),
  };
}

function fakePage() {
  const fetched = [];
  return {
    fetched,
    location: { origin: ORIGIN },
    fetch: async (input) => {
      fetched.push(String(input));
      return { status: 200, body: String(input), clone() { return { ...this }; } };
    },
  };
}

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

test("an asset is downloaded once, then answered from the cache; the game file always goes out", async () => {
  const page = fakePage();
  const caches = fakeCaches([`${ASSET_CACHE_PREFIX}v1`]);
  installAssetCache(page, "v2", caches);
  await page.fetch("/assets/models/city/a.glb");
  await settle();
  const again = await page.fetch("/assets/models/city/a.glb");
  await page.fetch("/game_bg.wasm");
  await page.fetch("/game_bg.wasm");
  await settle();
  assert.deepEqual(page.fetched, ["/assets/models/city/a.glb", "/game_bg.wasm", "/game_bg.wasm"]);
  assert.equal(again.body, "/assets/models/city/a.glb");
  assert.deepEqual(page.__retreatAssetCache(), { hits: 1, downloads: 1, stored: 1, unavailable: false });
  assert.deepEqual([...caches.stores.keys()], [`${ASSET_CACHE_PREFIX}v2`]);
});

test("a failed download is not kept", async () => {
  const page = fakePage();
  page.fetch = async (input) => {
    page.fetched.push(String(input));
    return { status: 404, clone() { return { ...this }; } };
  };
  installAssetCache(page, "v1", fakeCaches());
  await page.fetch("/assets/missing.glb");
  await settle();
  await page.fetch("/assets/missing.glb");
  assert.equal(page.fetched.length, 2);
  assert.equal(page.__retreatAssetCache().stored, 0);
});

test("without Cache Storage every request goes to the network", async () => {
  const page = fakePage();
  installAssetCache(page, "v1", undefined);
  await page.fetch("/assets/a.glb");
  await page.fetch("/assets/a.glb");
  assert.equal(page.fetched.length, 2);
  assert.equal(page.__retreatAssetCache().unavailable, true);
});

test("a cache that cannot be opened falls back to the network", async () => {
  const page = fakePage();
  const caches = { open: () => Promise.reject(new Error("denied")), keys: () => Promise.reject(new Error("denied")) };
  installAssetCache(page, "v1", caches);
  await page.fetch("/assets/a.glb");
  assert.equal(page.fetched.length, 1);
  assert.equal(page.__retreatAssetCache().unavailable, true);
});
