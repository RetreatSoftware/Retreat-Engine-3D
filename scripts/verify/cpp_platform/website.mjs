// The website (Retreat-Website) for cpp_platform.mjs: its source and build, a throwaway PostgreSQL, the owner
// commands and the running site (a trimmed copy of Retreat-Arena's scripts/platform/website.mjs: the engine cannot
// depend on a game).
//
// Source: the commit pinned in WEBSITE_COMMIT, fetched into target/website/<first 12>/. To try an unpushed website,
// set RETREAT_WEBSITE_DIR to its checkout (the run says so). PostgreSQL: only the server binaries (RETREAT_PG_BIN,
// else PATH, else the newest installed); trust auth on a free 127.0.0.1 port, deleted when the check ends.

import { execFileSync, spawn, spawnSync } from "node:child_process";
import { appendFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, rmSync } from "node:fs";
import { createServer } from "node:net";
import { tmpdir } from "node:os";
import { delimiter, join, resolve } from "node:path";

export const WEBSITE_REPOSITORY = "https://github.com/RetreatSoftware/Retreat-Website.git";
export const WEBSITE_COMMIT = "440d86a10d17c0b1db95e03895c5773aa7241275";

const EXE = process.platform === "win32" ? ".exe" : "";

/** The website checkout to build: RETREAT_WEBSITE_DIR, or the pinned commit under target/website/. */
export function websiteCheckout(engineRoot) {
  const override = process.env.RETREAT_WEBSITE_DIR;
  if (override) {
    console.log(`website: using the website in ${override} (RETREAT_WEBSITE_DIR), not the pinned one`);
    return resolve(override);
  }
  const checkout = join(engineRoot, "target", "website", WEBSITE_COMMIT.slice(0, 12));
  if (existsSync(join(checkout, "Cargo.toml"))) return checkout;
  console.log(`website: fetching Retreat-Website ${WEBSITE_COMMIT.slice(0, 7)} into ${checkout}`);
  rmSync(checkout, { recursive: true, force: true });
  mkdirSync(checkout, { recursive: true });
  const git = (...args) =>
    execFileSync("git", ["-c", "core.longpaths=true", ...args], { cwd: checkout, stdio: ["ignore", "ignore", "inherit"], windowsHide: true });
  try {
    git("init", "-q");
    git("remote", "add", "origin", WEBSITE_REPOSITORY);
    git("fetch", "-q", "--depth", "1", "origin", WEBSITE_COMMIT);
    git("checkout", "-q", "FETCH_HEAD");
  } catch (error) {
    rmSync(checkout, { recursive: true, force: true });
    throw new Error(`cannot fetch Retreat-Website ${WEBSITE_COMMIT} from ${WEBSITE_REPOSITORY}: ${error.message}. Check the network, or set RETREAT_WEBSITE_DIR.`);
  }
  return checkout;
}

/** Builds `retreat_site` in `checkout` (into `targetDir`) and returns the binary's path. */
export function buildWebsite(checkout, targetDir) {
  console.log(`website: building retreat_site (${checkout})`);
  const result = spawnSync("cargo", ["build", "-p", "retreat_site"], {
    cwd: checkout,
    env: { ...process.env, CARGO_TARGET_DIR: targetDir },
    stdio: "inherit",
    windowsHide: true,
  });
  if (result.status !== 0) throw new Error(`building retreat_site in ${checkout} failed (exit ${result.status})`);
  return join(targetDir, "debug", `retreat_site${EXE}`);
}

/** A free TCP port on 127.0.0.1. */
export function freePort() {
  return new Promise((resolvePort, rejectPort) => {
    const server = createServer();
    server.on("error", rejectPort);
    server.listen(0, "127.0.0.1", () => {
      const { port } = server.address();
      server.close(() => resolvePort(port));
    });
  });
}

/** The folder with `initdb`, `pg_ctl` and `createdb` (see the header for the order). */
export function postgresBinDir() {
  const initdb = `initdb${EXE}`;
  const fromEnv = process.env.RETREAT_PG_BIN;
  if (fromEnv) {
    if (existsSync(join(fromEnv, initdb))) return fromEnv;
    throw new Error(`RETREAT_PG_BIN is ${fromEnv} but it holds no ${initdb}`);
  }
  for (const dir of (process.env.PATH ?? "").split(delimiter)) {
    if (dir && existsSync(join(dir, initdb))) return dir;
  }
  for (const root of ["C:/Program Files/PostgreSQL", "/usr/lib/postgresql"]) {
    if (!existsSync(root)) continue;
    const versions = readdirSync(root)
      .filter((name) => /^\d+(\.\d+)?$/.test(name))
      .sort((a, b) => Number.parseFloat(b) - Number.parseFloat(a));
    for (const version of versions) {
      const dir = join(root, version, "bin");
      if (existsSync(join(dir, initdb))) return dir;
    }
  }
  throw new Error("PostgreSQL's initdb was not found. Install PostgreSQL (its server binaries), or set RETREAT_PG_BIN to the folder holding initdb.");
}

/** Starts a throwaway PostgreSQL; returns `{ url, stop }`. */
export async function startThrowawayPostgres() {
  const bin = postgresBinDir();
  const dir = mkdtempSync(join(tmpdir(), "retreat-engine-e2e-pg-"));
  const data = join(dir, "data");
  const port = await freePort();
  // `pg_ctl start` leaves the server running with pg_ctl's standard streams: with pipes, spawnSync would
  // wait for the server to end. So nothing is piped; failures are in the tool's exit code and the log.
  const run = (tool, args) => {
    const result = spawnSync(join(bin, `${tool}${EXE}`), args, { stdio: "ignore", windowsHide: true });
    if (result.status !== 0) throw new Error(`${tool} ${args.join(" ")} failed (exit ${result.status}); PostgreSQL log: ${join(dir, "postgres.log")}`);
  };
  run("initdb", ["-D", data, "-U", "postgres", "--auth=trust", "--encoding=UTF8", "--locale=C", "--no-sync"]);
  const socketLine = process.platform === "win32" ? "" : `unix_socket_directories = '${dir}'\n`;
  appendFileSync(join(data, "postgresql.conf"), `\nport = ${port}\nlisten_addresses = '127.0.0.1'\nfsync = off\n${socketLine}`);
  run("pg_ctl", ["-D", data, "-l", join(dir, "postgres.log"), "-w", "-t", "60", "start"]);
  const stop = () => {
    spawnSync(join(bin, `pg_ctl${EXE}`), ["-D", data, "-m", "immediate", "-w", "stop"], { stdio: "ignore", windowsHide: true });
    rmSync(dir, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 });
  };
  try {
    run("createdb", ["-h", "127.0.0.1", "-p", String(port), "-U", "postgres", "retreat"]);
  } catch (error) {
    stop();
    throw error;
  }
  return { url: `postgres://postgres@127.0.0.1:${port}/retreat`, stop };
}

/** Runs `retreat_site owner <line>` and returns its JSON answer (throws with the site's message). */
export function ownerCommand(siteExe, databaseUrl, line) {
  const result = spawnSync(siteExe, ["owner", ...line.split(" ")], {
    encoding: "utf8",
    env: { ...process.env, RETREAT_DATABASE_URL: databaseUrl },
    windowsHide: true,
  });
  if (result.status !== 0) throw new Error(`retreat_site owner ${line.split(" ")[0]} failed: ${result.stderr}`);
  return JSON.parse(result.stdout);
}

/** The first value of `key` anywhere in a JSON value (the owner answer nests the new key). */
export function findKey(value, key) {
  if (value === null || typeof value !== "object") return undefined;
  if (key in value) return value[key];
  for (const child of Object.values(value)) {
    const found = findKey(child, key);
    if (found !== undefined) return found;
  }
  return undefined;
}

/** Starts `retreat_site serve` (on `port`, else a free one); resolves with `{ url, process }` once /health answers. */
export async function startSite(siteExe, databaseUrl, buildsDir, logFile, port = undefined) {
  port ??= await freePort();
  const site = spawn(siteExe, ["serve"], {
    env: { ...process.env, RETREAT_DATABASE_URL: databaseUrl, RETREAT_BIND: `127.0.0.1:${port}`, RETREAT_BUILDS_DIR: buildsDir },
    stdio: ["ignore", "pipe", "pipe"],
    windowsHide: true,
  });
  for (const stream of [site.stdout, site.stderr]) stream.on("data", (chunk) => appendFileSync(logFile, chunk));
  const url = `http://127.0.0.1:${port}`;
  for (let attempt = 0; attempt < 120; attempt++) {
    if (site.exitCode !== null) throw new Error(`retreat_site serve exited (${site.exitCode}); log: ${logFile}`);
    try {
      const answer = await fetch(`${url}/health`);
      if (answer.ok) return { url, process: site };
    } catch {
      // Not listening yet.
    }
    await new Promise((wake) => setTimeout(wake, 500));
  }
  throw new Error(`retreat_site serve did not answer /health within 60 s; log: ${logFile}`);
}
