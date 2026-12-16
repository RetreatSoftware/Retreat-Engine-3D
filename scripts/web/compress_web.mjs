// Compressed copies of a web build's files (used by build_web.mjs --release and the C++ web-release build): `<file>.br`
// and, for the C++ build, `<file>.gz`, kept only when they save enough. A server sends a copy to a browser that accepts
// its encoding; nothing is compressed while serving.
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { brotliCompressSync, constants as zlibConstants, gzipSync } from "node:zlib";
import { listFiles } from "./asset_version.mjs";
import { COMPRESSED_SUFFIX, GZIP_SUFFIX } from "./web_sizes.mjs";

/** A compressed copy is kept only when it is at most this share of the file (PNG and OGG are not). */
const COMPRESS_GAIN = 0.9;
/** The server answers this file itself; its copy in the folder is only for static file servers. */
export const SERVER_OFFER_FILE = "retreat-server.json";

function brotli(bytes) {
  return brotliCompressSync(bytes, {
    params: {
      [zlibConstants.BROTLI_PARAM_QUALITY]: zlibConstants.BROTLI_MAX_QUALITY,
      // The largest window browsers decode (16 MiB).
      [zlibConstants.BROTLI_PARAM_LGWIN]: zlibConstants.BROTLI_MAX_WINDOW_BITS,
      [zlibConstants.BROTLI_PARAM_SIZE_HINT]: bytes.length,
    },
  });
}

/** Writes the compressed copies of every file of the build in `folder` (not its offer file or `scripts/`). */
export function compressWebFolder(folder, { gzip = false } = {}) {
  const codings = [[COMPRESSED_SUFFIX, brotli]];
  if (gzip) codings.push([GZIP_SUFFIX, (bytes) => gzipSync(bytes, { level: 9 })]);
  for (const file of listFiles(folder)) {
    if (file.endsWith(SERVER_OFFER_FILE) || file.startsWith(join(folder, "scripts"))) continue;
    const bytes = readFileSync(file);
    for (const [suffix, compress] of codings) {
      const compressed = compress(bytes);
      if (compressed.length <= bytes.length * COMPRESS_GAIN) writeFileSync(file + suffix, compressed);
    }
  }
}
