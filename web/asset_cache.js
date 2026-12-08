// The page's art cache (scaling plan S2 follow-up, 2026-12-08). Art a game frees and wants again
// (Dungeon-Crawler's city after a dungeon trip) was downloaded again, because nothing kept it:
// the LAN server answers `no-store` and Chrome keeps no HTTP cache for a page reached through a
// certificate warning anyway (Retreat-Engine-3D `CLAUDE.md`, "LAN browser play"). So the page keeps
// asset files itself, in the browser's Cache Storage (on disk, outside the WASM heap), under a name
// that carries the build's asset version: a rebuild with other art starts a new cache and the old
// ones are deleted. Only same-origin GET requests under `/assets/` are kept; the game file, the
// page, its scripts and `retreat-server.json` are always fetched fresh. When Cache Storage is not
// available (an insecure page, a private window that refuses it) every request goes to the network
// as before.
//
// `index.html` installs it before the game starts (the WASM glue calls `window.fetch`).
// Tests: `node --test scripts/web/asset_cache.test.mjs`.

/** The prefix of every art cache's name; the build's asset version follows it. */
export const ASSET_CACHE_PREFIX = "retreat-assets-";

/** Whether a request is one the art cache keeps: a GET of a same-origin file under `/assets/`. */
export function isCachedAsset(url, method, pageOrigin) {
  if ((method ?? "GET").toUpperCase() !== "GET") return false;
  let parsed;
  try {
    parsed = new URL(url, pageOrigin);
  } catch {
    return false;
  }
  return parsed.origin === pageOrigin && parsed.pathname.includes("/assets/");
}

/** The caches of other builds, which `installAssetCache` deletes. */
export function staleAssetCaches(names, current) {
  return names.filter((name) => name.startsWith(ASSET_CACHE_PREFIX) && name !== current);
}

/**
 * Wraps `target.fetch` (the page's `window`) so asset files are answered from the cache named for
 * `version` when it holds them and stored there after a download. Returns the counters
 * `{ hits, downloads, stored, unavailable }`, also given by `target.__retreatAssetCache()`.
 */
export function installAssetCache(target, version, cacheStorage = target.caches) {
  const stats = { hits: 0, downloads: 0, stored: 0, unavailable: false };
  target.__retreatAssetCache = () => ({ ...stats });
  if (!cacheStorage || !version) {
    stats.unavailable = true;
    return stats;
  }
  const name = ASSET_CACHE_PREFIX + version;
  const opened = cacheStorage.open(name).catch(() => null);
  cacheStorage
    .keys()
    .then((names) => Promise.all(staleAssetCaches(names, name).map((stale) => cacheStorage.delete(stale))))
    .catch(() => {});
  const plainFetch = target.fetch.bind(target);
  const pageOrigin = target.location.origin;
  target.fetch = async (input, init) => {
    const url = typeof input === "string" || input instanceof URL ? String(input) : input.url;
    const method = init?.method ?? (typeof input === "object" && "method" in input ? input.method : "GET");
    if (!isCachedAsset(url, method, pageOrigin)) return plainFetch(input, init);
    const cache = await opened;
    if (!cache) {
      stats.unavailable = true;
      return plainFetch(input, init);
    }
    const key = new URL(url, pageOrigin).href;
    const kept = await cache.match(key).catch(() => undefined);
    if (kept) {
      stats.hits += 1;
      return kept;
    }
    stats.downloads += 1;
    const response = await plainFetch(input, init);
    if (response.status === 200) {
      cache.put(key, response.clone()).then(
        () => (stats.stored += 1),
        () => {},
      );
    }
    return response;
  };
  return stats;
}
