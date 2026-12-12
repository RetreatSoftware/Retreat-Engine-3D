// A bad network on one PC, for scripts/verify/cpp_net.mjs: forwards UDP between clients and the game server with loss
// and delay each way, and forwards HTTP (pages and signaling), rewriting the server's candidate in the answer to
// point at the UDP relay. Lifted from engine/spikes/net/proxy.mjs.
import { createSocket } from "node:dgram";
import { createServer, request as httpRequest } from "node:http";

/**
 * Resolves with { httpPort, counts, close() }. `lossPercent` and `delayMs` apply in each direction; losses come in runs
 * of `burstPackets` on average; while `blackhole()` is true everything is lost.
 */
export async function startProxy({ address, serverHttpPort, lossPercent = 0, burstPackets = 1, delayMs = 0, blackhole = () => false }) {
  const counts = { forwarded: 0, dropped: 0 };
  let closed = false;
  const queue = [];
  let pumping = false;
  const pump = () => {
    const now = performance.now();
    while (!closed && queue.length > 0 && queue[0].due <= now) queue.shift().send();
    if (!closed && queue.length > 0) setImmediate(pump);
    else pumping = false;
  };
  // Two-state (Gilbert) loss.
  const losing = new Set();
  const lost = (direction) => {
    const loss = lossPercent / 100;
    if (burstPackets <= 1) return Math.random() < loss;
    const stop = 1 / burstPackets;
    if (losing.has(direction)) {
      if (Math.random() < stop) losing.delete(direction);
    } else if (Math.random() < (loss * stop) / (1 - loss)) losing.add(direction);
    return losing.has(direction);
  };
  const forward = (send, direction) => {
    if (blackhole() || lost(direction)) {
      counts.dropped += 1;
      return;
    }
    counts.forwarded += 1;
    if (delayMs === 0) return send();
    queue.push({ due: performance.now() + delayMs, send });
    if (!pumping) {
      pumping = true;
      setImmediate(pump);
    }
  };

  const relay = createSocket("udp4");
  const upstreams = new Map();
  let serverUdp = null;
  relay.on("message", (data, from) => {
    const key = `${from.address}:${from.port}`;
    let upstream = upstreams.get(key);
    if (!upstream) {
      upstream = createSocket("udp4");
      upstream.on("message", (reply) => forward(() => relay.send(reply, from.port, from.address), "down"));
      upstream.on("error", () => {});
      upstreams.set(key, upstream);
    }
    forward(() => upstream.send(data, serverUdp, address), "up");
  });
  relay.on("error", () => {});
  await new Promise((done) => relay.bind(0, address, done));
  const udpPort = relay.address().port;

  const signaling = createServer((incoming, outgoing) => {
    const chunks = [];
    incoming.on("data", (chunk) => chunks.push(chunk));
    incoming.on("end", () => {
      const isOffer = incoming.url === "/rtc";
      const options = { host: address, port: serverHttpPort, path: incoming.url, method: incoming.method, headers: incoming.headers };
      const forwarded = httpRequest(options, (response) => {
        const parts = [];
        response.on("data", (part) => parts.push(part));
        response.on("end", () => {
          let payload = Buffer.concat(parts);
          if (isOffer) {
            let added = false;
            const lines = payload.toString().split("\r\n").flatMap((line) => {
              if (!line.startsWith("a=candidate")) return [line];
              const fields = line.split(" ");
              serverUdp = Number(fields[5]);
              if (added) return [];
              added = true;
              fields[4] = address;
              fields[5] = String(udpPort);
              return [fields.join(" ")];
            });
            payload = Buffer.from(lines.join("\r\n"));
          }
          outgoing.writeHead(response.statusCode, { "content-type": response.headers["content-type"] ?? "text/plain" });
          outgoing.end(payload);
        });
      });
      forwarded.on("error", () => outgoing.writeHead(502).end());
      forwarded.end(Buffer.concat(chunks));
    });
  });
  await new Promise((done) => signaling.listen(0, address, done));
  return {
    counts,
    httpPort: signaling.address().port,
    close() {
      closed = true;
      relay.close();
      for (const upstream of upstreams.values()) upstream.close();
      signaling.close();
      signaling.closeAllConnections();
    },
  };
}
