#!/usr/bin/env node
// A browser plays on a C++ game server through the website, end to end (CLAUDE.md "C++ website link"):
//
//   1. the website on a throwaway PostgreSQL with the seeded games, a server key for `arena`, and builds/arena = the
//      C++ sandbox web build;
//   2. the sandbox as `--server`, linked with RETREAT_PLATFORM_URL / RETREAT_PLATFORM_KEY (relay and identity);
//   3. headless Chrome: sign up, Play; the framed build reads the server's relay id from retreat-server.json, sends
//      its offer through the website, is verified and joins under the platform's player id, and plays;
//   4. the website is stopped: the match goes on; it is started again, the connection is cut, and the player rejoins;
//   5. a native client with the already used token is refused.
//
// Needs the native-debug build, target/web_cpp (`build_web.mjs --cpp web-dev`), PostgreSQL server binaries, cargo and
// Chrome or Edge. Logs: target/platform/.
import { spawn, spawnSync } from "node:child_process";
import { appendFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { endBrowser, findBrowser, startBrowserWithRenderer } from "../web/browser_launch.mjs";
import { buildWebsite, findKey, ownerCommand, startSite, startThrowawayPostgres, websiteCheckout } from "./cpp_platform/website.mjs";

const ROOT = resolve(fileURLToPath(import.meta.url), "..", "..", "..");
const SANDBOX = join(ROOT, "engine", "build", "native-debug", "sandbox", "retreat_sandbox.exe");
const WEB_BUILD = join(ROOT, "target", "web_cpp");
const LOGS = join(ROOT, "target", "platform");
const TIMEOUT_SECONDS = 900;

const cleanups = [];
function cleanUp() {
  while (cleanups.length > 0) {
    try {
      cleanups.pop()();
    } catch (error) {
      console.error(`cpp_platform: cleanup: ${error.message}`);
    }
  }
}
function killTree(child) {
  if (!child || child.exitCode !== null || child.signalCode !== null) return;
  if (process.platform === "win32") spawnSync("taskkill", ["/PID", String(child.pid), "/T", "/F"], { stdio: "ignore", windowsHide: true });
  else child.kill("SIGKILL");
}
const sleep = (ms) => new Promise((wake) => setTimeout(wake, ms));
async function waitFor(what, seconds, ready) {
  const deadline = Date.now() + seconds * 1000;
  let last = "";
  while (Date.now() < deadline) {
    try {
      const value = await ready();
      if (value) return value;
    } catch (error) {
      last = error.message;
    }
    await sleep(100);
  }
  throw new Error(`timed out after ${seconds} s waiting for ${what}${last ? ` (last: ${last})` : ""}`);
}
function startSandbox(name, args, env = {}) {
  const logFile = join(LOGS, `${name}.log`);
  writeFileSync(logFile, "");
  let output = "";
  const child = spawn(SANDBOX, ["--headless", "--no-render", ...args], { cwd: ROOT, env: { ...process.env, ...env }, windowsHide: true });
  for (const stream of [child.stdout, child.stderr]) {
    stream.on("data", (chunk) => {
      output += chunk;
      appendFileSync(logFile, chunk);
    });
  }
  cleanups.push(() => killTree(child));
  return { child, output: () => output, logFile };
}
async function openPage(devtools) {
  const { targetId } = await devtools.call("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await devtools.call("Target.attachToTarget", { targetId, flatten: true });
  await devtools.call("Page.enable", {}, sessionId);
  const evaluate = async (expression) => {
    const answer = await devtools.call("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true }, sessionId);
    if (answer.exceptionDetails) throw new Error(answer.exceptionDetails.exception?.description ?? answer.exceptionDetails.text);
    return answer.result.value;
  };
  return {
    evaluate,
    async open(url) {
      await devtools.call("Page.navigate", { url }, sessionId);
      await waitFor(`${url} to load`, 30, async () => (await evaluate("document.readyState")) === "complete" && (await evaluate("location.href")).startsWith(url));
    },
  };
}
const siteCommand = (page, line) =>
  page.evaluate(`(async () => {
    const session = await (await fetch("/api/v1/session")).json();
    const answer = await fetch("/api/v1/commands", {
      method: "POST",
      headers: { "content-type": "application/json", "x-retreat-csrf": session.csrf_token },
      body: JSON.stringify({ line: ${JSON.stringify(line)} }),
    });
    return { status: answer.status, body: await answer.json() };
  })()`);
const gameCommand = (page, line) =>
  page.evaluate(`document.querySelector("[data-play-frame]").contentWindow.__retreat.command(${JSON.stringify(line)}).then(() => "ok")`);
const joinsOf = (server) => [...server.output().matchAll(/joined as player `(p_[0-9a-f]{32})`/g)].map((match) => match[1]);

async function main() {
  for (const needed of [SANDBOX, join(WEB_BUILD, "index.html")]) {
    if (!existsSync(needed)) throw new Error(`${needed} is missing; build native-debug and \`build_web.mjs --cpp web-dev\` first`);
  }
  mkdirSync(LOGS, { recursive: true });

  const checkout = websiteCheckout(ROOT);
  const siteTarget = process.env.RETREAT_WEBSITE_DIR ? join(checkout, "target") : join(ROOT, "target", "website-target");
  const siteExe = buildWebsite(checkout, siteTarget);
  const database = await startThrowawayPostgres();
  cleanups.push(database.stop);
  const builds = mkdtempSync(join(tmpdir(), "retreat-engine-e2e-builds-"));
  cleanups.push(() => rmSync(builds, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 }));
  cpSync(WEB_BUILD, join(builds, "arena"), { recursive: true });
  ownerCommand(siteExe, database.url, "site.owner.games_seed");
  const serverKey = findKey(ownerCommand(siteExe, database.url, "site.owner.server_key_create arena"), "server_key");
  let site = await startSite(siteExe, database.url, builds, join(LOGS, "website.log"));
  cleanups.push(() => killTree(site.process));
  const port = Number(new URL(site.url).port);

  const server = startSandbox("server", ["--server", "0"], { RETREAT_PLATFORM_URL: site.url, RETREAT_PLATFORM_KEY: serverKey });
  const signaling = await waitFor("the server to listen", 60, () => server.output().match(/signaling (http:\/\/127\.0\.0\.1:\d+)/)?.[1]);
  await waitFor("the server to register with the website", 30, () => server.output().includes("retreat-relay: registered"));

  cleanups.push(endBrowser);
  const { devtools } = await startBrowserWithRenderer(findBrowser(), { size: "1280,800" }, "cpp_platform");
  const page = await openPage(devtools);
  await page.open(`${site.url}/`);
  const signup = await siteCommand(page, "site.account.signup e2e-player@example.com E2E_Player long-password-1");
  if (signup.status !== 200) throw new Error(`sign up failed: ${JSON.stringify(signup.body)}`);
  await page.open(`${site.url}/games/arena`);
  const submitted = Date.now();
  await page.evaluate(`document.querySelector('form[action="/games/arena/play"]').submit(); "sent"`);
  await waitFor("the Play page with the game frame", 30, () => page.evaluate(`!!document.querySelector("[data-play-frame]")`));
  const usedToken = await page.evaluate(`new URL(document.querySelector("[data-play-frame]").src).hash.split("play_token=")[1]`);
  await waitFor("the browser player to join", 300, () => gameCommand(page, "assert.net_joined"));
  const firstJoinMs = Date.now() - submitted;
  const player = await waitFor("the server to name the platform player", 10, () => joinsOf(server)[0]);
  await gameCommand(page, "net.send sandbox.tally_add shared 4");
  await sleep(2000);
  await gameCommand(page, "assert.tally shared 4");
  console.log(`cpp_platform: joined as ${player} ${firstJoinMs} ms after Play (page load included)`);

  // The website goes away: the running match does not notice.
  killTree(site.process);
  await sleep(5000);
  await gameCommand(page, "net.send sandbox.tally_add shared 4");
  await sleep(2000);
  await gameCommand(page, "assert.net_joined");
  await gameCommand(page, "assert.tally shared 8");
  console.log("cpp_platform: the match went on with the website stopped");

  // It comes back: the server registers again under the same id and a cut connection is rebuilt through it.
  site = await startSite(siteExe, database.url, builds, join(LOGS, "website.log"), port);
  await waitFor("the server to register again", 30, () => (server.output().match(/retreat-relay: registered/g) ?? []).length >= 2);
  const dropped = Date.now();
  await gameCommand(page, "net.drop_link");
  await waitFor("the player to rejoin", 90, () => joinsOf(server).length >= 2 && gameCommand(page, "assert.net_joined"));
  const rejoinMs = Date.now() - dropped;
  if (joinsOf(server)[1] !== player) throw new Error(`rejoined as ${joinsOf(server)[1]}, not ${player}`);
  console.log(`cpp_platform: rejoined as the same player ${rejoinMs} ms after the connection was cut`);

  // A used token is only good for the client that resumes with it.
  const thief = startSandbox("reused_token_client", ["--real-time", "--connect", signaling, "--identity-token", usedToken]);
  const refusal = await waitFor("the server to refuse the used token", 60, () => server.output().split("\n").find((line) => line.includes("denied by the identity check")));
  if (!refusal.includes("token_used")) throw new Error(`refused, but not with token_used: ${refusal}`);
  killTree(thief.child);
  console.log("cpp_platform: passed");
}

const watchdog = setTimeout(() => {
  console.error(`cpp_platform: FAILED: more than ${TIMEOUT_SECONDS} s`);
  cleanUp();
  process.exit(1);
}, TIMEOUT_SECONDS * 1000);
for (const signal of ["SIGINT", "SIGTERM", "SIGBREAK"]) process.on(signal, () => (cleanUp(), process.exit(1)));
try {
  await main();
  clearTimeout(watchdog);
  cleanUp();
  process.exit(0);
} catch (error) {
  console.error(`cpp_platform: FAILED: ${error.stack ?? error.message} (logs in ${LOGS})`);
  clearTimeout(watchdog);
  cleanUp();
  process.exit(1);
}
