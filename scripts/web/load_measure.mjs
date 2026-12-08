// What a page downloaded and how much memory its browser holds, for `run_in_browser.mjs --measure`
// (scaling plan S2, 2026-12-07: art streaming's before and after numbers). The runner feeds it the
// DevTools `Network.loadingFinished` events and, at every page line starting with `perf-` (a mark the
// script sets, e.g. `perf.counts`), prints one `measure` line: seconds since the page was opened, bytes
// downloaded so far by kind, and the private memory of the browser's GPU process (SwiftShader keeps
// textures and buffers there) and renderer process (the page, its JavaScript and the WASM memory).
//
// The pure parts (kind of a file, the summary line) are tested in `load_measure.test.mjs`.

import { spawnSync } from "node:child_process";

/** The kind a downloaded file counts as, from its URL path. */
export function downloadKind(url) {
  const path = new URL(url, "http://x").pathname.toLowerCase();
  if (path.endsWith(".wasm") || path.endsWith(".js") || path.endsWith(".html")) return "code";
  if (path.endsWith(".glb") || path.endsWith(".gltf") || path.endsWith(".prefab.json")) return "models";
  if (path.endsWith(".png") || path.endsWith(".jpg") || path.endsWith(".ktx2")) return "images";
  if (path.endsWith(".wav") || path.endsWith(".ogg")) return "sounds";
  return "other";
}

/**
 * The group a downloaded file counts in, for the per-folder breakdown: `code` (wasm, js, html),
 * `models/<folder>` for files under `assets/models/<folder>/`, `<folder>` for other `assets/<folder>/`
 * files, else `other`.
 */
export function downloadGroup(url) {
  const path = new URL(url, "http://x").pathname.toLowerCase();
  if (downloadKind(url) === "code") return "code";
  const parts = path.split("/").filter((part) => part !== "");
  if (parts[0] !== "assets" || parts.length < 3) return "other";
  if (parts[1] === "models" && parts.length >= 4) return `models/${parts[2]}`;
  return parts[1];
}

/** Sums finished downloads by kind and by group. */
export class DownloadTally {
  constructor() {
    this.urls = new Map();
    this.bytes = { code: 0, models: 0, images: 0, sounds: 0, other: 0 };
    this.groups = new Map();
    this.requests = 0;
  }

  /** `Network.responseReceived`: remembers which URL a request id is. */
  responseReceived(requestId, url) {
    this.urls.set(requestId, url);
  }

  /** `Network.loadingFinished`: adds its bytes (on the wire) to its kind. */
  loadingFinished(requestId, encodedDataLength) {
    const url = this.urls.get(requestId);
    if (url === undefined || url.startsWith("data:")) return;
    this.bytes[downloadKind(url)] += encodedDataLength;
    const group = downloadGroup(url);
    this.groups.set(group, (this.groups.get(group) ?? 0) + encodedDataLength);
    this.requests += 1;
  }

  total() {
    return Object.values(this.bytes).reduce((sum, value) => sum + value, 0);
  }
}

const MB = 1e6;

/** One `measure` line (MB = 1,000,000 bytes, like download sizes). */
export function measureLine(mark, seconds, tally, memory) {
  const kinds = Object.entries(tally.bytes)
    .map(([kind, bytes]) => `${kind}=${(bytes / MB).toFixed(1)}`)
    .join(" ");
  const gpu = memory ? (memory.gpu / MB).toFixed(0) : "?";
  const renderer = memory ? (memory.renderer / MB).toFixed(0) : "?";
  return `measure mark=${mark} t=${seconds.toFixed(1)}s downloaded_mb=${(tally.total() / MB).toFixed(1)} requests=${tally.requests} (${kinds}) gpu_process_mb=${gpu} renderer_mb=${renderer}`;
}

/** One `measure-groups` line: bytes so far per group (`downloadGroup`), sorted by name. */
export function groupLine(mark, tally) {
  const groups = [...tally.groups.entries()]
    .sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))
    .map(([group, bytes]) => `${group}=${(bytes / MB).toFixed(1)}`)
    .join(" ");
  return `measure-groups mark=${mark} ${groups}`;
}

/**
 * Private memory of this run's browser processes (Windows only: `null` elsewhere), found by the
 * profile folder on their command line: the GPU process and the renderer(s).
 */
export function browserMemory(profile) {
  if (process.platform !== "win32" || !profile) return null;
  const needle = profile.replaceAll("'", "''");
  const script =
    "Get-CimInstance Win32_Process -Filter \"Name='chrome.exe' OR Name='msedge.exe'\" | " +
    `Where-Object { $_.CommandLine -like '*${needle}*' } | ` +
    "ForEach-Object { $t = if ($_.CommandLine -match '--type=([a-z-]+)') { $Matches[1] } else { 'browser' }; \"$t $($_.PrivatePageCount)\" }";
  const result = spawnSync("powershell", ["-NoProfile", "-Command", script], { encoding: "utf8" });
  if (result.status !== 0) return null;
  const memory = { gpu: 0, renderer: 0 };
  for (const line of result.stdout.split(/\r?\n/)) {
    const [type, bytes] = line.trim().split(" ");
    if (type === "gpu-process") memory.gpu += Number(bytes);
    if (type === "renderer") memory.renderer += Number(bytes);
  }
  return memory;
}
