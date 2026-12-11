# Transport spike (migration task N)

Throwaway code. The decision and the numbers are in the repository `CLAUDE.md`, "C++ network transport".

```
node engine/spikes/net/spike.mjs          # build native server/client and the web client
node engine/spikes/net/run.mjs            # all measurements; or: native browser secure loss reconnect load
```

- `src/server.cpp`: `POST /rtc` signaling, echo on every channel, serves the web client over HTTP and HTTPS.
- `src/client.cpp`, `src/web_client.cpp`: the same load natively and on the browser's `RTCPeerConnection`.
- `proxy.mjs`: loss, burst loss, delay and outages between them.
- `SPIKE_SCTP` overrides usrsctp settings (`src/sctp.hpp`); `--lifetime 0` gives `maxRetransmits=0`.

The WebTransport baseline numbers came from a scratch Rust program (wtransport) that is not committed.
